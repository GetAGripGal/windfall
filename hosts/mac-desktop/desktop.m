/* SPDX-License-Identifier: MIT */
/*
 * The card draws the whole desktop of a stock Mac (issue 319): for one start, macOS's window server gets the desktop renderer's
 * Metal device (AddonDesktop.bundle, as on the Raspberry Pi) in place of the Mac's own GPU. Not run in a window server yet.
 *
 * Only the frameworks that put the screen together get it. VideoToolbox, which encodes the picture for Screen Sharing, keeps the
 * Mac's GPU. If the renderer isn't there, or the window server keeps dying (renderer/metal/windfall_desktop.h), so does everyone.
 * The device goes by the Mac's own GPU's port and ID: apps ask the window server which GPU draws a display, and look for that one
 * in their own list, which is right for them, because they draw their windows on it.
 */
#import <CoreFoundation/CoreFoundation.h>
#import <Foundation/Foundation.h>
#import <IOKit/IOKitLib.h>
#import <Metal/Metal.h>
#import <VideoToolbox/VideoToolbox.h>
#include <dlfcn.h>
#include <objc/message.h>
#include <os/log.h>
#include <pthread.h>
#include <stdarg.h>
#include "../../renderer/metal/malum_gpu_proto.h"
#include "addon_slot.h"

static void say(const char *format, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *format, ...) {
    char line[400];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof line, format, args);
    va_end(args);
    static os_log_t out;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ out = os_log_create("org.windfall.desktop", "desktop"); });
    os_log(out, "%{public}s", line);
    if (getenv("WINDFALL_DESKTOP_TEST")) fprintf(stderr, "desktop: %s\n", line);
}

static bool window_server(void) {
    static dispatch_once_t once;
    static bool is;
    dispatch_once(&once, ^{ is = !strcmp(getprogname(), "WindowServer"); });
    return is;
}

/* --- The renderer's device --- */

typedef id (*DesktopDevice)(uint32_t) NS_RETURNS_RETAINED;

static id<MTLDevice> start_card(id<MTLDevice> mac) {
    /* The window server has 30 seconds to find a GPU, so the renderer has to run already: no waiting here */
    if (access(MG_READY, F_OK)) {
        say("the renderer isn't running: the Mac's own GPU draws");
        return nil;
    }
    if (![(id)mac respondsToSelector:@selector(acceleratorPort)]) {
        say("%s has no port: the Mac's own GPU draws", mac.name.UTF8String);
        return nil;
    }
    const mach_port_t port = ((mach_port_t(*)(id, SEL))objc_msgSend)(mac, @selector(acceleratorPort));
    const char *path = getenv("WINDFALL_DESKTOP_TEST") ?: ADDON_DESKTOP_BUNDLE;
    void *addon = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    const DesktopDevice make = addon ? (DesktopDevice)dlsym(addon, ADDON_DESKTOP_SYMBOL) : NULL;
    if (!make) {
        say("the Mac's own GPU draws: %s", dlerror());
        return nil;
    }
    id<MTLDevice> dev = make(port);
    say(dev ? "the card draws the desktop, in place of %s (port 0x%x)" : "the renderer refused: %s draws (port 0x%x)", mac.name.UTF8String,
        port);
    return dev;
}

static id<MTLDevice> card(id<MTLDevice> mac) {
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    static __thread bool starting; /* what the start itself asks Metal for is the Mac's */
    static bool tried;
    static id<MTLDevice> dev;
    if (starting || !mac || !window_server()) return nil;
    pthread_mutex_lock(&lock);
    if (!tried) {
        tried = starting = true;
        @autoreleasepool {
            dev = start_card(mac);
        }
        starting = false;
    }
    pthread_mutex_unlock(&lock);
    return dev;
}

/* --- What the window server asks Metal for --- */

static bool draws_the_screen(const void *from) {
    Dl_info in;
    if (!dladdr(__builtin_extract_return_addr((void *)from), &in) || !in.dli_fname) return false;
    const char *file = strrchr(in.dli_fname, '/');
    file = file ? file + 1 : in.dli_fname;
    return !strcmp(file, "SkyLight") || !strcmp(file, "QuartzCore") || !strcmp(file, "CoreDisplay") || getenv("WINDFALL_DESKTOP_TEST");
}

static NSArray<id<MTLDevice>> *card_only(NSArray<id<MTLDevice>> *all, const void *from) {
    if (!window_server() || !draws_the_screen(from)) return all;
    id<MTLDevice> dev = card(all.firstObject);
    return dev ? @[ dev ] : all;
}

static NSArray<id<MTLDevice>> *copy_all_devices(void) NS_RETURNS_RETAINED {
    return card_only(MTLCopyAllDevices(), __builtin_return_address(0));
}

static NSArray<id<MTLDevice>> *copy_all_devices_with_observer(id<NSObject> __strong *observer,
                                                              MTLDeviceNotificationHandler handler) NS_RETURNS_RETAINED {
    return card_only(MTLCopyAllDevicesWithObserver(observer, handler), __builtin_return_address(0));
}

static id<MTLDevice> create_default_device(void) NS_RETURNS_RETAINED {
    id<MTLDevice> mac = MTLCreateSystemDefaultDevice();
    if (!mac) return nil;
    return card_only(@[ mac ], __builtin_return_address(0)).firstObject;
}

extern id<MTLDevice> MTLCopyDeviceForRegistryID(uint64_t registry_id) NS_RETURNS_RETAINED; /* not in Apple's headers */
static id<MTLDevice> copy_device_for_id(uint64_t registry_id) NS_RETURNS_RETAINED {
    id<MTLDevice> mac = MTLCopyDeviceForRegistryID(registry_id);
    if (!mac) return nil;
    return card_only(@[ mac ], __builtin_return_address(0)).firstObject;
}

/* --- Apple's compressed surfaces, which the card can't read ---
 * QuartzCore asks these two settings before it makes a surface. Answered here, nothing is stored on the Mac. Apps ask for
 * themselves: they need CAEnableIOSurfaceCompression off in the global settings. */
static Boolean app_boolean(CFStringRef key, CFStringRef app, Boolean *valid) {
    if (window_server() && key && (CFEqual(key, CFSTR("CAEnableIOSurfaceCompression")) || CFEqual(key, CFSTR("CAEnableFramebufferCompression")))) {
        if (valid) *valid = true;
        return false;
    }
    return CFPreferencesGetAppBooleanValue(key, app, valid);
}

/* Video, such as the moving wallpaper, comes compressed all the same, and the Mac's own hardware has to unpack it. The device
 * (MalumAltraMetal.m) calls these two with its lock held; what they return is valid until the next call. */
static CVPixelBufferRef unpack(IOSurfaceRef from, OSType type) {
    enum { kSizes = 4 };
    static VTPixelTransferSessionRef session;
    static CVPixelBufferRef out[kSizes], locked;
    static unsigned next;
    static OSStatus said;
    if (locked) CVPixelBufferUnlockBaseAddress(locked, kCVPixelBufferLock_ReadOnly);
    locked = NULL;
    const size_t w = IOSurfaceGetWidth(from), h = IOSurfaceGetHeight(from);
    CVPixelBufferRef in = NULL, to = NULL;
    OSStatus r = session ? noErr : VTPixelTransferSessionCreate(NULL, &session);
    if (!r) r = CVPixelBufferCreateWithIOSurface(NULL, from, NULL, &in);
    for (int i = 0; i < kSizes; i++)
        if (out[i] && CVPixelBufferGetWidth(out[i]) == w && CVPixelBufferGetHeight(out[i]) == h && CVPixelBufferGetPixelFormatType(out[i]) == type)
            to = out[i];
    if (!r && !to) {
        CVPixelBufferRef *slot = &out[next++ % kSizes];
        if (*slot) CVPixelBufferRelease(*slot);
        *slot = NULL;
        r = CVPixelBufferCreate(NULL, w, h, type, (__bridge CFDictionaryRef)@{ (id)kCVPixelBufferIOSurfacePropertiesKey : @{} }, slot);
        to = *slot;
    }
    if (!r && type != kCVPixelFormatType_32BGRA) { /* the same matrix, so that only the depth and the layout change */
        CFTypeRef matrix = CVBufferCopyAttachment(in, kCVImageBufferYCbCrMatrixKey, NULL);
        r = VTSessionSetProperty(session, kVTPixelTransferPropertyKey_DestinationYCbCrMatrix, matrix ?: kCVImageBufferYCbCrMatrix_ITU_R_709_2);
        if (matrix) CFRelease(matrix);
    }
    if (!r) r = VTPixelTransferSessionTransferImage(session, in, to);
    if (!r) r = CVPixelBufferLockBaseAddress(to, kCVPixelBufferLock_ReadOnly);
    if (in) CVPixelBufferRelease(in);
    if (r) {
        if (r != said) say("a compressed picture of type 0x%08x can't be unpacked: %d", IOSurfaceGetPixelFormat(from), (int)r);
        said = r;
        return NULL;
    }
    return locked = to;
}

/* The picture as BGRA8, or NULL. */
__attribute__((visibility("default"))) const void *windfall_linear_surface(IOSurfaceRef from, size_t *pitch);
const void *windfall_linear_surface(IOSurfaceRef from, size_t *pitch) {
    CVPixelBufferRef to = unpack(from, kCVPixelFormatType_32BGRA);
    if (!to) return NULL;
    *pitch = CVPixelBufferGetBytesPerRow(to);
    return CVPixelBufferGetBaseAddress(to);
}

/* A 4:2:0 picture with 8 bits, a third of BGRA's bytes, and how to make RGB of it. 0 for other surfaces, and nothing is done. */
__attribute__((visibility("default"))) int windfall_video_surface(IOSurfaceRef from, struct mg_video *m, const void *planes[2]);
int windfall_video_surface(IOSurfaceRef from, struct mg_video *m, const void *planes[2]) {
    bool full;
    switch (IOSurfaceGetPixelFormat(from)) {
    case kCVPixelFormatType_Lossless_420YpCbCr8BiPlanarVideoRange:
    case kCVPixelFormatType_Lossless_420YpCbCr10PackedBiPlanarVideoRange:
    case kCVPixelFormatType_Lossy_420YpCbCr8BiPlanarVideoRange:
    case kCVPixelFormatType_Lossy_420YpCbCr10PackedBiPlanarVideoRange: full = false; break;
    case kCVPixelFormatType_Lossless_420YpCbCr8BiPlanarFullRange:
    case kCVPixelFormatType_Lossless_420YpCbCr10PackedBiPlanarFullRange:
    case kCVPixelFormatType_Lossy_420YpCbCr8BiPlanarFullRange: full = true; break;
    default: return 0;
    }
    CVPixelBufferRef to = unpack(from, full ? kCVPixelFormatType_420YpCbCr8BiPlanarFullRange : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange);
    if (!to) return 0;
    double kr = .2126, kb = .0722;
    CFTypeRef matrix = CVBufferCopyAttachment(to, kCVImageBufferYCbCrMatrixKey, NULL);
    if (matrix && CFEqual(matrix, kCVImageBufferYCbCrMatrix_ITU_R_601_4)) kr = .299, kb = .114;
    if (matrix && CFEqual(matrix, kCVImageBufferYCbCrMatrix_ITU_R_2020)) kr = .2627, kb = .0593;
    if (matrix) CFRelease(matrix);
    const double kg = 1 - kr - kb, red = 2 * (1 - kr), blue = 2 * (1 - kb), chroma = full ? 1 : 255 / 224.0;
    m->w = (uint32_t)CVPixelBufferGetWidth(to);
    m->h = (uint32_t)CVPixelBufferGetHeight(to);
    m->ypitch = (uint32_t)CVPixelBufferGetBytesPerRowOfPlane(to, 0);
    m->cpitch = (uint32_t)CVPixelBufferGetBytesPerRowOfPlane(to, 1);
    m->scale = full ? 1 : 255 / 219.0;
    m->zero = full ? 0 : 16 / 255.0;
    m->red = red * chroma;
    m->blue = blue * chroma;
    m->green_cb = kb * blue / kg * chroma;
    m->green_cr = kr * red / kg * chroma;
    planes[0] = CVPixelBufferGetBaseAddressOfPlane(to, 0);
    planes[1] = CVPixelBufferGetBaseAddressOfPlane(to, 1);
    return 1;
}

/* dyld gives every other image the first function for the second. */
__attribute__((used, section("__DATA,__interpose"))) static const struct {
    const void *ours, *apples;
} kInterpose[] = {
    {(const void *)copy_all_devices, (const void *)MTLCopyAllDevices},
    {(const void *)copy_all_devices_with_observer, (const void *)MTLCopyAllDevicesWithObserver},
    {(const void *)create_default_device, (const void *)MTLCreateSystemDefaultDevice},
    {(const void *)copy_device_for_id, (const void *)MTLCopyDeviceForRegistryID},
    {(const void *)app_boolean, (const void *)CFPreferencesGetAppBooleanValue},
};

/* WINDFALL_DESKTOP_TEST=PATH/AddonDesktop: any program of Apple's then goes by WindowServer's name, makes the device and uses it a little.
 * What this shows: the bundle's arm64e code gets on with macOS's, whose processors check signed pointers (the Altra's and the Pi's don't). */
__attribute__((constructor)) static void loaded(void) {
    if (getenv("WINDFALL_DESKTOP_TEST")) setprogname("WindowServer"); /* the bundle looks at the name, too */
    say("loaded into %s, process %d", getprogname(), getpid());
    if (!getenv("WINDFALL_DESKTOP_TEST") || !window_server()) return;
    @autoreleasepool {
        NSArray<id<MTLDevice>> *all = copy_all_devices();
        id<MTLDevice> dev = all.firstObject;
        say("first device: class %s", dev ? object_getClassName(dev) : "none");
        id<MTLCommandQueue> queue = [dev newCommandQueue];
        id<MTLBuffer> buffer = [dev newBufferWithLength:4096 options:MTLResourceStorageModeShared];
        MTLTextureDescriptor *desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:64 height:64 mipmapped:NO];
        desc.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
        id<MTLTexture> texture = [dev newTextureWithDescriptor:desc];
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        id<MTLCommandBuffer> commands = [queue commandBuffer];
        [commands addCompletedHandler:^(id<MTLCommandBuffer> finished) {
            (void)finished;
            dispatch_semaphore_signal(done);
        }];
        [commands commit];
        const bool ran = commands && !dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC));
        say("queue %s, buffer %s, texture %s, command buffer %s", queue ? "yes" : "no", buffer.contents ? "yes" : "no",
            texture.width == 64 ? "yes" : "no", ran ? "finished" : "did NOT finish");
    }
}
