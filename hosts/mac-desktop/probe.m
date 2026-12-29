/* SPDX-License-Identifier: MIT */
/*
 * Only looks, for issue 319: which Metal devices does macOS's window server ask for, who asks, and in which pixel formats do
 * windows reach it? Every call goes on to macOS unchanged. probe.sh loads it for one start of the window server.
 *   log show --last 5m --info --predicate 'subsystem == "org.windfall.probe"'
 * WINDFALL_PROBE_STDERR=1 also writes to stderr, for tests in ordinary programs.
 */
#import <Foundation/Foundation.h>
#import <IOSurface/IOSurfaceRef.h>
#import <Metal/Metal.h>
#include <dlfcn.h>
#include <mach-o/loader.h>
#include <objc/runtime.h>
#include <os/log.h>
#include <os/lock.h>
#include <stdarg.h>
#include <stdatomic.h>

#define MOST_LINES 300 /* a program that asks for every frame must not fill the log */

static void say(const char *format, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *format, ...) {
    static _Atomic int lines;
    if (atomic_load(&lines) >= MOST_LINES || atomic_fetch_add(&lines, 1) >= MOST_LINES) return;
    char line[400];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof line, format, args);
    va_end(args);
    static os_log_t out;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ out = os_log_create("org.windfall.probe", "probe"); });
    os_log(out, "%{public}s", line);
    if (getenv("WINDFALL_PROBE_STDERR")) fprintf(stderr, "probe: %s\n", line);
}

/* "SkyLight WSGetDefaultMetalAccelerator+52": who called */
static void caller_name(const void *address, char *text, size_t size) {
    Dl_info in;
    address = __builtin_extract_return_addr((void *)address);
    if (!address || !dladdr(address, &in) || !in.dli_fname) {
        snprintf(text, size, "?");
        return;
    }
    const char *file = strrchr(in.dli_fname, '/');
    snprintf(text, size, "%s %s", file ? file + 1 : in.dli_fname, in.dli_sname ? in.dli_sname : "?");
}

/* --- Surfaces that become textures: one line for each new pair of pixel format and Metal format --- */

#define MOST_FORMATS 64
static struct {
    uint32_t surface;
    MTLPixelFormat metal;
} gFormats[MOST_FORMATS];
static int gFormatCount;
static os_unfair_lock gFormatLock = OS_UNFAIR_LOCK_INIT;

static void saw_surface(MTLTextureDescriptor *desc, IOSurfaceRef surface) {
    if (!surface) return;
    const uint32_t format = IOSurfaceGetPixelFormat(surface);
    const MTLPixelFormat metal = desc.pixelFormat;
    bool new = true;
    os_unfair_lock_lock(&gFormatLock);
    for (int i = 0; i < gFormatCount && new; i++) new = gFormats[i].surface != format || gFormats[i].metal != metal;
    if (gFormatCount == MOST_FORMATS) new = false;
    if (new) {
        gFormats[gFormatCount].surface = format;
        gFormats[gFormatCount++].metal = metal;
    }
    os_unfair_lock_unlock(&gFormatLock);
    if (!new) return;
    char name[5] = {(char)(format >> 24), (char)(format >> 16), (char)(format >> 8), (char)format, 0};
    for (int i = 0; i < 4; i++) if (name[i] < 32 || name[i] > 126) name[i] = '.';
    say("surface format '%s' (0x%08x) as Metal format %lu, %zux%zu, usage 0x%lx%s", name, format, (unsigned long)metal,
        IOSurfaceGetWidth(surface), IOSurfaceGetHeight(surface), (unsigned long)desc.usage,
        name[0] == '&' ? ": compressed" : "");
}

typedef id (*MakeTexture)(id, SEL, MTLTextureDescriptor *, IOSurfaceRef, NSUInteger) NS_RETURNS_RETAINED;

/* The device's class makes the textures. Its method is wrapped once, before the caller gets the device. */
static void watch_textures(id<MTLDevice> device) {
    static Class seen[8];
    static int count;
    static os_unfair_lock lock = OS_UNFAIR_LOCK_INIT;
    const SEL sel = @selector(newTextureWithDescriptor:iosurface:plane:);
    Class cls = object_getClass(device);
    os_unfair_lock_lock(&lock);
    bool new = count < 8;
    for (int i = 0; i < count && new; i++) new = seen[i] != cls;
    if (new) seen[count++] = cls;
    os_unfair_lock_unlock(&lock);
    if (!new) return;
    Method method = class_getInstanceMethod(cls, sel);
    if (!method) return;
    const MakeTexture was = (MakeTexture)method_getImplementation(method);
    id (^wrapped)(id, MTLTextureDescriptor *, IOSurfaceRef, NSUInteger) NS_RETURNS_RETAINED =
        ^id(id self, MTLTextureDescriptor *desc, IOSurfaceRef surface, NSUInteger plane) NS_RETURNS_RETAINED {
            saw_surface(desc, surface);
            return was(self, sel, desc, surface, plane);
        };
    class_replaceMethod(cls, sel, imp_implementationWithBlock(wrapped), method_getTypeEncoding(method));
    say("watching the textures of class %s", class_getName(cls));
}

/* --- Who asks for a device --- */

extern id<MTLDevice> MTLCopyDeviceForRegistryID(uint64_t registry_id) NS_RETURNS_RETAINED; /* not in Apple's headers */

static void saw_devices(const char *call, const void *from, NSArray<id<MTLDevice>> *all) {
    char who[256];
    caller_name(from, who, sizeof who);
    say("%s from %s: %lu", call, who, (unsigned long)all.count);
    for (id<MTLDevice> dev in all) {
        say("  %s, id 0x%llx%s%s", dev.name.UTF8String, dev.registryID, dev.removable ? ", removable" : "",
            dev.headless ? ", headless" : "");
        watch_textures(dev);
    }
}

static NSArray<id<MTLDevice>> *copy_all_devices(void) NS_RETURNS_RETAINED {
    NSArray *all = MTLCopyAllDevices();
    saw_devices("MTLCopyAllDevices", __builtin_return_address(0), all);
    return all;
}

static NSArray<id<MTLDevice>> *copy_all_devices_with_observer(id<NSObject> __strong *observer,
                                                              MTLDeviceNotificationHandler handler) NS_RETURNS_RETAINED {
    NSArray *all = MTLCopyAllDevicesWithObserver(observer, handler);
    saw_devices("MTLCopyAllDevicesWithObserver", __builtin_return_address(0), all);
    return all;
}

static id<MTLDevice> create_default_device(void) NS_RETURNS_RETAINED {
    id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
    saw_devices("MTLCreateSystemDefaultDevice", __builtin_return_address(0), dev ? @[ dev ] : @[]);
    return dev;
}

static id<MTLDevice> copy_device_for_id(uint64_t registry_id) NS_RETURNS_RETAINED {
    id<MTLDevice> dev = MTLCopyDeviceForRegistryID(registry_id);
    saw_devices("MTLCopyDeviceForRegistryID", __builtin_return_address(0), dev ? @[ dev ] : @[]);
    return dev;
}

/* dyld gives every other image the first function for the second. */
__attribute__((used, section("__DATA,__interpose"))) static const struct {
    const void *ours, *metals;
} kInterpose[] = {
    {(const void *)copy_all_devices, (const void *)MTLCopyAllDevices},
    {(const void *)copy_all_devices_with_observer, (const void *)MTLCopyAllDevicesWithObserver},
    {(const void *)create_default_device, (const void *)MTLCreateSystemDefaultDevice},
    {(const void *)copy_device_for_id, (const void *)MTLCopyDeviceForRegistryID},
};

__attribute__((constructor)) static void loaded(void) {
    Dl_info self;
    const struct mach_header *head = dladdr(&kInterpose, &self) ? self.dli_fbase : NULL;
    const char *slice = !head ? "?" : (head->cpusubtype & ~CPU_SUBTYPE_MASK) == CPU_SUBTYPE_ARM64E ? "arm64e" : "arm64";
    say("loaded into %s, process %d, %s", getprogname(), getpid(), slice);
}
