// SPDX-License-Identifier: MIT
//
// `windfall-amdgpu desktop`: extend the macOS desktop onto the card's monitor.
//
// No kernel display driver is involved. The tool asks WindowServer for a virtual
// display the size of the mode `modeset` set, so macOS arranges windows on it like
// any other monitor. ScreenCaptureKit hands over each frame WindowServer
// composites for that display, with the rectangles that changed, and the tool copies
// those rectangles into the scanout surface in VRAM.
//
// CGVirtualDisplay is private CoreGraphics API (Chromium's display tests use the
// same interface); it is looked up at run time so a missing class fails cleanly.

#import <CoreGraphics/CoreGraphics.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#import <IOKit/pwr_mgt/IOPMLib.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>

#include "desktop_mac.hpp"
#include "newest_frame.hpp"

#include <atomic>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <objc/message.h>
#include <unistd.h>
#include <cstdio>
#include <ctime>

@interface CGVirtualDisplayDescriptor : NSObject
@property(retain, nullable) dispatch_queue_t queue;
@property(retain, nullable) NSString *name;
@property(nonatomic) unsigned int maxPixelsHigh;
@property(nonatomic) unsigned int maxPixelsWide;
@property(nonatomic) CGSize sizeInMillimeters;
@property(nonatomic) unsigned int serialNum;
@property(nonatomic) unsigned int productID;
@property(nonatomic) unsigned int vendorID;
@property(copy, nullable) void (^terminationHandler)(void); // macOS passes arguments that are not all objects: ARC must not touch them
@end

@interface CGVirtualDisplayMode : NSObject
- (instancetype _Nonnull)initWithWidth:(NSUInteger)width height:(NSUInteger)height refreshRate:(CGFloat)refreshRate;
@end

@interface CGVirtualDisplaySettings : NSObject
@property(nonatomic) unsigned int hiDPI;
@property(retain, nonatomic, nullable) NSArray *modes;
@end

@interface CGVirtualDisplay : NSObject
@property(readonly, nonatomic) CGDirectDisplayID displayID;
- (instancetype _Nullable)initWithDescriptor:(CGVirtualDisplayDescriptor *_Nonnull)descriptor;
- (BOOL)applySettings:(CGVirtualDisplaySettings *_Nonnull)settings;
@end

namespace {

const windfall_desktop::Target *g_target = nullptr;
bool g_gpu = false; // frames go by the target's copy_rects (GPU DMA)
uint64_t g_frames = 0, g_pixels = 0, g_start_ms = 0;
std::atomic<bool> g_heard{false}; // macOS sent something for the display, if only that nothing changed
std::atomic<bool> g_direct{false}; // a program's own frames are on the monitor
std::atomic<int> g_settling{0}; // changes of the capture's rate under way: macOS loses what changed between two pictures then
bool g_yields = false; // one of them waits for it: no flip to the virtual display's (g_queue only)
std::atomic<bool> g_alone{false};  // no other display draws frames of this one's size
uint64_t g_shown = 0;  // how many so far
CGDirectDisplayID g_display = 0;
SCStreamConfiguration *g_config = nil;
SCStream *open_capture(int attempts);
dispatch_queue_t g_arrivals = nullptr;
dispatch_queue_t g_looks = nullptr; // what asks WindowServer, which answers only when it has drawn: the pointer, other displays
dispatch_queue_t g_queue = nullptr; // the rest
using Newest = windfall_desktop::NewestFrame<CMSampleBufferRef>;
Newest g_newest; // it stays there during a program's own frames: macOS may send no other until something changes

// ARC may release a local after its last use, even before dispatch_main(); a released
// timer source stops firing. Keep every long-lived object here.
id g_keep[9];

uint64_t now_ms() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return uint64_t(ts.tv_sec) * 1000u + uint64_t(ts.tv_nsec) / 1000000u;
}

uint64_t now_us() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return uint64_t(ts.tv_sec) * 1000000u + uint64_t(ts.tv_nsec) / 1000u;
}

// How evenly pictures come while something moves. After a longer pause nothing moved
struct Cadence {
    static constexpr uint64_t kStill = 250000;
    uint64_t last = 0, longest = 0;
    uint32_t late = 0, missed = 0; // gaps of more than one refresh, and the refreshes that they left out
    void picture(uint64_t now, uint32_t hz) {
        const uint64_t gap = last ? now - last : kStill, refresh = 1000000 / hz;
        last = now;
        if (gap >= kStill) return;
        if (gap > longest) longest = gap;
        if (gap > refresh * 3 / 2) ++late, missed += uint32_t((gap + refresh / 2) / refresh - 1);
    }
} g_cadence; // g_queue only

// Two for each refresh of the display: with exactly one, macOS leaves out about two pictures a second (measured at 60 Hz)
CMTime capture_interval(double fps, uint32_t hz) { return CMTimeMake(1000, int32_t((fps > 0 && fps < hz ? fps : hz * 2.0) * 1000)); }

// Leave the monitor black rather than frozen on the last desktop frame.
void clear_screen() {
    if (!g_target) return;
    const auto &t = *g_target;
    for (uint32_t y = 0; y < t.height; ++y)
        for (uint32_t x = 0; x < t.width; ++x) t.fb[size_t(y) * t.pitch + x] = 0xff000000u;
    t.flush(t.cookie);
    if (t.home) t.home(t.cookie);
}

// Target::only: the Mac's other displays, off while this runs. The function is private; display tools use it to "disconnect" one.
// kCGConfigureForAppOnly: macOS takes it back itself if this process dies
std::atomic<uint32_t> g_off_count{0};
CGDirectDisplayID g_off[16];
bool switch_displays(const CGDirectDisplayID *displays, uint32_t count, bool on) {
    using Set = CGError (*)(CGDisplayConfigRef, CGDirectDisplayID, bool);
    static const auto set = reinterpret_cast<Set>(dlsym(RTLD_DEFAULT, "CGSConfigureDisplayEnabled"));
    CGDisplayConfigRef config = nullptr;
    if (!set || CGBeginDisplayConfiguration(&config) != kCGErrorSuccess) return false;
    for (uint32_t i = 0; i < count; ++i)
        if (set(config, displays[i], on) != kCGErrorSuccess) return CGCancelDisplayConfiguration(config), false;
    return CGCompleteDisplayConfiguration(config, on ? kCGConfigureForSession : kCGConfigureForAppOnly) == kCGErrorSuccess;
}
void others_off() {
    CGDirectDisplayID online[16];
    uint32_t count = 0;
    if (!CGDisplayIsOnline(g_display) || !CGDisplayIsActive(g_display)) { // never without any
        fprintf(stderr, "macOS doesn't show this display yet, so the others stay on\n");
        return;
    }
    CGGetOnlineDisplayList(16, online, &count);
    uint32_t others = 0;
    for (uint32_t i = 0; i < count; ++i)
        if (online[i] != g_display) g_off[others++] = online[i];
    g_off_count = others; // before the call: leave() may come meanwhile
    if (others && !switch_displays(g_off, others, false)) {
        g_off_count = 0;
        fprintf(stderr, "macOS didn't turn the other displays off\n");
    }
    bool off = false;
    for (int attempt = 0; g_off_count && !off && attempt < 50; ++attempt) { // it takes a moment, and ends a capture that has begun
        CGGetOnlineDisplayList(16, online, &count);
        off = count == 1 && online[0] == g_display;
        if (!off) usleep(100000);
    }
    for (uint32_t i = 0; i < others && g_off_count; ++i) printf("Display %u is %s until this ends\n", g_off[i], off ? "off" : "asked to go off, and still there,");
    fflush(stdout);
}
void others_on() {
    const uint32_t count = g_off_count.exchange(0);
    if (!count || switch_displays(g_off, count, true)) return;
    for (uint32_t i = 0; i < count; ++i) // one may have been unplugged meanwhile
        if (!switch_displays(&g_off[i], 1, true)) fprintf(stderr, "display %u doesn't come back: plug it in again, or log out\n", g_off[i]);
}

// Ends the capture and lets go of the virtual display before the process ends.
std::atomic<bool> g_leaving{false};
[[noreturn]] void leave(int status) {
    while (g_leaving.exchange(true)) pause(); // another thread does it
    clear_screen();
    others_on(); // while there is still this display
    if (SCStream *stream = g_keep[2]) {
        dispatch_semaphore_t stopped = dispatch_semaphore_create(0);
        [stream stopCaptureWithCompletionHandler:^(NSError *) { dispatch_semaphore_signal(stopped); }];
        dispatch_semaphore_wait(stopped, dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC));
    }
    g_keep[2] = g_keep[0] = nil;
    usleep(300000); // WindowServer hears of it
    exit(status);
}

// The pointer's picture, as large as macOS draws it on a display of one pixel per point: false if it is the same as last time.
// AppKit is looked up at run time; without it, or in a session that has no pointer, it is an arrow.
struct Pointer {
    static constexpr uint32_t kSide = windfall_desktop::Target::kPointerSide;
    uint32_t pixels[kSide * kSide] = {};
    int32_t hotX = 0, hotY = 0;
    uint64_t hash = 0;

    bool look() {
        static const bool appkit = dlopen("/System/Library/Frameworks/AppKit.framework/AppKit", RTLD_LAZY) != nullptr;
        uint32_t now[kSide * kSide] = {};
        CGPoint hot = CGPointZero;
        CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CGContextRef c = CGBitmapContextCreate(now, kSide, kSide, 8, kSide * 4, space, uint32_t(kCGImageAlphaPremultipliedFirst) | uint32_t(kCGBitmapByteOrder32Little));
        CGColorSpaceRelease(space);
        if (!c) return false;
        id cursor = appkit ? [NSClassFromString(@"NSCursor") valueForKey:@"currentSystemCursor"] : nil;
        id image = [cursor valueForKey:@"image"];
        const CGSize size = image ? [[image valueForKey:@"size"] sizeValue] : CGSizeZero;
        using Get = CGImageRef (*)(id, SEL, CGRect *, id, id);
        const CGImageRef picture = image ? reinterpret_cast<Get>(objc_msgSend)(image, NSSelectorFromString(@"CGImageForProposedRect:context:hints:"), nullptr, nil, nil) : nullptr;
        if (picture && size.width >= 1 && size.height >= 1) {
            const double scale = MIN(1.0, MIN(kSide / size.width, kSide / size.height));
            const double w = size.width * scale, h = size.height * scale;
            CGContextDrawImage(c, CGRectMake(0, kSide - h, w, h), picture); // Core Graphics counts from the bottom
            const CGPoint p = [[cursor valueForKey:@"hotSpot"] pointValue];
            hot = CGPointMake(p.x * scale, p.y * scale);
        } else {
            const CGPoint arrow[] = {{1, 1}, {1, 17}, {5, 13.5}, {7.5, 19}, {10, 18}, {7.5, 12.5}, {12.5, 12.5}};
            CGContextTranslateCTM(c, 0, kSide);
            CGContextScaleCTM(c, 1, -1);
            CGContextAddLines(c, arrow, sizeof arrow / sizeof *arrow);
            CGContextClosePath(c);
            CGContextSetRGBFillColor(c, 0, 0, 0, 1);
            CGContextSetRGBStrokeColor(c, 1, 1, 1, 1);
            CGContextDrawPath(c, kCGPathFillStroke);
            hot = CGPointMake(1, 1);
        }
        CGContextRelease(c);
        hotX = int32_t(lround(hot.x)), hotY = int32_t(lround(hot.y));
        uint64_t sum = 0xcbf29ce484222325ull;
        for (const uint32_t p : now) sum = (sum ^ p) * 0x100000001b3ull;
        if (sum == hash) return false;
        hash = sum;
        memcpy(pixels, now, sizeof pixels);
        return true;
    }
} g_pointer;

CGRect g_bounds; // the display's place on the desktop. On g_looks

// Once a second, on g_looks: CGDisplayBounds() alone can take 38 ms while the desktop is drawn
void look_displays(CGDirectDisplayID display) {
    static uint64_t looked = 0;
    if (looked && now_ms() - looked < 1000) return;
    looked = now_ms();
    g_bounds = CGDisplayBounds(display);
    CGDirectDisplayID active[16];
    uint32_t count = 0;
    if (CGGetActiveDisplayList(16, active, &count) != kCGErrorSuccess) return;
    bool now = true;
    for (uint32_t i = 0; i < count; ++i) {
        CGDisplayModeRef mode = active[i] == display ? nullptr : CGDisplayCopyDisplayMode(active[i]);
        if (mode && CGDisplayModeGetPixelWidth(mode) == g_target->width && CGDisplayModeGetPixelHeight(mode) == g_target->height) now = false;
        if (mode) CGDisplayModeRelease(mode);
    }
    if (g_alone && !now) printf("  Another display has this one's size: a desktop that the card draws comes here by way of the Mac\n"), fflush(stdout);
    g_alone = now;
}

int32_t g_at[3] = {-1, 0, 0}; // the pointer as last told: whether it is there, and where. On g_looks

// On g_looks, during a program's own frames; the card hears of it on g_queue
void look_pointer() {
    static uint64_t looked = 0;
    const auto &t = *g_target;
    int32_t at[3] = {0, 0, 0};
    NSData *image = nil;
    if (now_ms() - looked >= 50) {
        looked = now_ms();
        if (g_pointer.look()) image = [NSData dataWithBytes:g_pointer.pixels length:sizeof g_pointer.pixels];
    }
    const CGRect r = g_bounds;
    CGEventRef e = CGEventCreate(nullptr);
    const CGPoint p = e ? CGEventGetLocation(e) : CGPointMake(-1e6, -1e6);
    if (e) CFRelease(e);
    if (CGRectContainsPoint(r, p) && r.size.width > 0) {
        const double pixels = t.width / r.size.width;
        at[0] = 1, at[1] = int32_t((p.x - r.origin.x) * pixels) - g_pointer.hotX, at[2] = int32_t((p.y - r.origin.y) * pixels) - g_pointer.hotY;
    }
    if (!image && !memcmp(at, g_at, sizeof at)) return;
    memcpy(g_at, at, sizeof at);
    const bool on = at[0];
    const int32_t x = at[1], y = at[2];
    dispatch_async(g_queue, ^{
      g_target->pointer(g_target->cookie, on && g_direct, x, y, static_cast<const uint32_t *>(image.bytes));
    });
}

// Device memory: aligned 32-bit stores only (memcpy's wide unaligned stores fault on the BAR).
void copy_rect(const uint8_t *base, size_t stride, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    const auto &t = *g_target;
    for (uint32_t row = 0; row < h; ++row) {
        const auto *src = reinterpret_cast<const uint32_t *>(base + size_t(y + row) * stride) + x;
        volatile uint32_t *dst = t.fb + size_t(y + row) * t.pitch + x;
        for (uint32_t i = 0; i < w; ++i) dst[i] = src[i] | 0xff000000u;
    }
    g_pixels += uint64_t(w) * h;
}

// On g_queue: a picture that is on the card already gets the monitor's next refresh
bool g_presents = false;
void present_later() {
    if (g_presents) return;
    g_presents = true;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_MSEC / 2), g_queue, ^{
      g_presents = false;
      if (!g_direct && !g_yields && g_gpu && g_target->present(g_target->cookie)) present_later();
    });
}

// On g_queue, which must not wait here: a program's own frames need it every millisecond, or their renderer takes this tool for dead
void draw_newest() {
    static uint64_t waits = 0; // since when the monitor hasn't taken the last picture
    const auto &t = *g_target;
    if (g_direct || g_yields) return waits = 0, g_newest.rest();
    if (g_gpu && t.ready && !t.ready(t.cookie)) {
        if (!waits) waits = now_ms();
        if (now_ms() - waits < 100) return dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_MSEC), g_queue, ^{ draw_newest(); });
    }
    waits = 0;
    static Newest::Taken now;
    if (!g_newest.take(now)) return;
    CVPixelBufferRef pixels = CMSampleBufferGetImageBuffer(now.frame);
    CVPixelBufferLockBaseAddress(pixels, kCVPixelBufferLock_ReadOnly);
    const auto *base = static_cast<const uint8_t *>(CVPixelBufferGetBaseAddress(pixels));
    const size_t stride = CVPixelBufferGetBytesPerRow(pixels);
    const auto take_all = [&] {
        now.rects[0][0] = now.rects[0][1] = 0;
        now.rects[0][2] = uint32_t(MIN(CVPixelBufferGetWidth(pixels), size_t(t.width)));
        now.rects[0][3] = uint32_t(MIN(CVPixelBufferGetHeight(pixels), size_t(t.height)));
        now.count = 1;
    };
    if (now.whole) take_all();
    const auto &rects = now.rects;
    unsigned count = base ? now.count : 0;
    if (count && g_gpu && !t.copy_rects(t.cookie, base, stride, rects, count)) {
        fprintf(stderr, "\nGPU copy failed; copying frames with the CPU from now on\n");
        g_gpu = false;
        take_all(), count = now.count; // no frame before it may have arrived, or it is in a buffer that isn't shown any more
        for (unsigned i = 0; i < count; ++i) copy_rect(base, stride, rects[i][0], rects[i][1], rects[i][2], rects[i][3]);
    } else if (count && g_gpu) {
        for (unsigned i = 0; i < count; ++i) g_pixels += uint64_t(rects[i][2]) * rects[i][3];
    } else {
        for (unsigned i = 0; i < count; ++i) copy_rect(base, stride, rects[i][0], rects[i][1], rects[i][2], rects[i][3]);
    }
    CVPixelBufferUnlockBaseAddress(pixels, kCVPixelBufferLock_ReadOnly);
    CFRelease(now.frame);
    if (!g_gpu) t.flush(t.cookie);
    ++g_frames;
    g_cadence.picture(now_us(), t.hz);
    if (g_gpu && t.present && t.present(t.cookie)) present_later();
}

} // namespace

@interface WindfallFrameSink : NSObject <SCStreamOutput, SCStreamDelegate>
@end

@implementation WindfallFrameSink
- (void)stream:(SCStream *)stream didOutputSampleBuffer:(CMSampleBufferRef)sample ofType:(SCStreamOutputType)type {
    if (type != SCStreamOutputTypeScreen || !CMSampleBufferIsValid(sample)) return;
    g_heard = true;
    CFArrayRef infos = CMSampleBufferGetSampleAttachmentsArray(sample, false);
    if (!infos || CFArrayGetCount(infos) < 1) return;
    NSDictionary *info = (__bridge NSDictionary *)CFArrayGetValueAtIndex(infos, 0);
    NSNumber *status = info[SCStreamFrameInfoStatus];
    if (!status || status.integerValue != SCFrameStatusComplete) return;
    CVPixelBufferRef pixels = CMSampleBufferGetImageBuffer(sample);
    if (!pixels) return;
    const CGRect all = CGRectMake(0, 0, MIN(CVPixelBufferGetWidth(pixels), size_t(g_target->width)), MIN(CVPixelBufferGetHeight(pixels), size_t(g_target->height)));
    NSArray *dirty = info[SCStreamFrameInfoDirtyRects];
    const bool whole = g_settling || !dirty.count || dirty.count > Newest::kRects;
    uint32_t rects[Newest::kRects][4];
    unsigned count = 0;
    if (!whole) {
        for (NSDictionary *d in dirty) {
            CGRect r;
            if (!CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)d, &r)) continue;
            r = CGRectIntersection(CGRectIntegral(r), all);
            if (CGRectIsEmpty(r)) continue;
            rects[count][0] = uint32_t(r.origin.x);
            rects[count][1] = uint32_t(r.origin.y);
            rects[count][2] = uint32_t(r.size.width);
            rects[count][3] = uint32_t(r.size.height);
            ++count;
        }
    }
    CFRetain(sample);
    CMSampleBufferRef old = nullptr;
    if (g_newest.put(sample, rects, count, whole, &old)) dispatch_async(g_queue, ^{ draw_newest(); });
    if (old) CFRelease(old);
}

- (void)stream:(SCStream *)stream didStopWithError:(NSError *)error {
    if (g_leaving) return;
    fprintf(stderr, "\ncapture stopped: %s\n", error.localizedDescription.UTF8String);
    if ([error.domain isEqualToString:SCStreamErrorDomain] && error.code == SCStreamErrorUserStopped) leave(1);
    // macOS rebuilds its displays when one comes or goes, Screen Sharing's too, and ends every capture then
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
      SCStream *again = nil;
      for (int attempt = 0; !again && !g_leaving && attempt < 15; ++attempt) {
          sleep(1);
          if (CGDisplayIsOnline(g_display)) again = open_capture(1);
      }
      dispatch_async(g_queue, ^{
        if (!again) {
            fprintf(stderr, "macOS doesn't show this display any more\n");
            leave(1);
        }
        g_keep[2] = again;
        if (g_newest.wake()) draw_newest(); // what comes next is whole
        printf("  capturing again\n");
        fflush(stdout);
      });
    });
}
@end

namespace {

// The capture of g_display, running; nil, and a word about it, if macOS doesn't give one
SCStream *open_capture(int attempts) {
    __block SCDisplay *display = nil;
    for (int attempt = 0; attempt < attempts && !display; ++attempt) {
        if (attempt) usleep(100000);
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        __block NSError *failure = nil;
        [SCShareableContent getShareableContentWithCompletionHandler:^(SCShareableContent *content, NSError *error) {
          failure = error;
          for (SCDisplay *d in content.displays)
              if (d.displayID == g_display) display = d;
          dispatch_semaphore_signal(done);
        }];
        dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
        if (failure) {
            fprintf(stderr,
                    "ScreenCaptureKit: %s\n"
                    "Allow Screen & System Audio Recording for the app that runs this tool (Terminal) in\n"
                    "System Settings > Privacy & Security, then run it again.\n",
                    failure.localizedDescription.UTF8String);
            return nil;
        }
    }
    if (!display) return fprintf(stderr, "the display isn't in ScreenCaptureKit's list\n"), nil;
    SCContentFilter *filter = [[SCContentFilter alloc] initWithDisplay:display excludingWindows:@[]];
    SCStream *stream = [[SCStream alloc] initWithFilter:filter configuration:g_config delegate:g_keep[1]];
    NSError *error = nil;
    if (![stream addStreamOutput:g_keep[1] type:SCStreamOutputTypeScreen sampleHandlerQueue:g_arrivals error:&error])
        return fprintf(stderr, "addStreamOutput: %s\n", error.localizedDescription.UTF8String), nil;
    dispatch_semaphore_t started = dispatch_semaphore_create(0);
    __block NSError *startError = nil;
    [stream startCaptureWithCompletionHandler:^(NSError *e) {
      startError = e;
      dispatch_semaphore_signal(started);
    }];
    dispatch_semaphore_wait(started, DISPATCH_TIME_FOREVER);
    if (startError) return fprintf(stderr, "startCapture: %s\n", startError.localizedDescription.UTF8String), nil;
    return stream;
}

} // namespace

namespace windfall_desktop {

int run(const Target &target, double fps, bool left) {
    g_target = &target;
    g_gpu = target.copy_rects != nullptr;
    @autoreleasepool {
        Class descriptorClass = NSClassFromString(@"CGVirtualDisplayDescriptor");
        Class displayClass = NSClassFromString(@"CGVirtualDisplay");
        Class settingsClass = NSClassFromString(@"CGVirtualDisplaySettings");
        Class modeClass = NSClassFromString(@"CGVirtualDisplayMode");
        if (!descriptorClass || !displayClass || !settingsClass || !modeClass) {
            fprintf(stderr, "this macOS has no CGVirtualDisplay\n");
            return 1;
        }
        dispatch_queue_attr_t urgent = dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INTERACTIVE, 0);
        dispatch_queue_t queue = g_queue = dispatch_queue_create("windfall.amdgpu.desktop", urgent);
        dispatch_queue_t arrivals = dispatch_queue_create("windfall.amdgpu.desktop.frames", urgent);

        // While the main display sleeps, macOS doesn't place a new display and sends no picture of it: wake it, and keep it awake.
        // Both end with this process.
        IOPMAssertionID awake = kIOPMNullAssertionID, active = kIOPMNullAssertionID;
        const bool slept = CGDisplayIsAsleep(CGMainDisplayID());
        IOPMAssertionDeclareUserActivity(CFSTR("Windfall desktop"), kIOPMUserActiveLocal, &active);
        if (IOPMAssertionCreateWithName(kIOPMAssertPreventUserIdleDisplaySleep, kIOPMAssertionLevelOn, CFSTR("Windfall desktop"), &awake) !=
            kIOReturnSuccess)
            fprintf(stderr, "macOS may put the display to sleep, which stops the picture\n");
        for (int attempt = 0; slept && attempt < 50 && CGDisplayIsAsleep(CGMainDisplayID()); ++attempt) usleep(100000);

        // Mirroring the main display needs no virtual display: WindowServer would composite it for nothing.
        CGDirectDisplayID displayID = CGMainDisplayID();
        if (!target.capture_main) {
            CGVirtualDisplayDescriptor *desc = [[descriptorClass alloc] init];
            desc.queue = queue;
            desc.name = @(target.name);
            desc.maxPixelsWide = target.width;
            desc.maxPixelsHigh = target.height;
            // About 96 dpi, so macOS picks a 1x scale for the mode.
            desc.sizeInMillimeters = CGSizeMake(target.width * 25.4 / 96.0, target.height * 25.4 / 96.0);
            desc.vendorID = target.vendor;
            desc.productID = target.product;
            desc.terminationHandler = ^{
              if (g_leaving) return;
              fprintf(stderr, "\nWindowServer removed the virtual display\n");
              leave(1);
            };
            CGVirtualDisplaySettings *settings = [[settingsClass alloc] init];
            settings.hiDPI = 0;
            settings.modes = @[ [[modeClass alloc] initWithWidth:target.width height:target.height refreshRate:target.hz] ];
            // macOS makes a color profile for every new number and remembers the display for good. Once there are
            // many (about 100), its lookup can get so slow that macOS repeats it every 5 seconds, and all displays stutter. So
            // the same number each time. macOS 27 may keep a display after its process is gone, and refuses a second with its
            // number: then one of the next, but never one outside these
            constexpr unsigned kSerials = 32;
            CGVirtualDisplay *display = nil;
            for (unsigned attempt = 0; !display && attempt < kSerials; ++attempt) {
                desc.serialNum = target.serial + attempt;
                display = [[displayClass alloc] initWithDescriptor:desc];
                if (display && ![display applySettings:settings]) display = nil;
            }
            if (!display) {
                fprintf(stderr, "WindowServer refused a virtual display of %ux%u\n", target.width, target.height);
                return 1;
            }
            g_keep[0] = display;
            displayID = display.displayID;
            printf("Virtual display %u created at %ux%u; waiting for WindowServer to add it\n", displayID, target.width,
                   target.height);

            // Put it beside the main display, top edges aligned (left with --left).
            for (int attempt = 0; attempt < 50; ++attempt) {
                uint32_t count = 0;
                CGDirectDisplayID online[16];
                CGGetOnlineDisplayList(16, online, &count);
                bool present = false;
                for (uint32_t i = 0; i < count; ++i) present |= online[i] == displayID;
                if (present) break;
                usleep(100000);
            }
            const CGRect main = CGDisplayBounds(CGMainDisplayID());
            const int32_t x = left ? int32_t(main.origin.x) - int32_t(target.width) : int32_t(CGRectGetMaxX(main));
            CGDisplayConfigRef cfg = nullptr;
            if (CGBeginDisplayConfiguration(&cfg) == kCGErrorSuccess) {
                CGConfigureDisplayOrigin(cfg, displayID, x, int32_t(main.origin.y));
                // macOS remembers the size this display had the last time, and also offers smaller ones
                NSArray *modes = CFBridgingRelease(CGDisplayCopyAllDisplayModes(displayID, nullptr));
                for (id m in modes) {
                    CGDisplayModeRef mode = (__bridge CGDisplayModeRef)m;
                    if (CGDisplayModeGetWidth(mode) != target.width || CGDisplayModeGetHeight(mode) != target.height ||
                        CGDisplayModeGetPixelWidth(mode) != target.width)
                        continue;
                    CGConfigureDisplayWithDisplayMode(cfg, displayID, mode, nullptr);
                    break;
                }
                if (CGCompleteDisplayConfiguration(cfg, kCGConfigureForSession) != kCGErrorSuccess)
                    fprintf(stderr, "could not place the display or set its size; do that in System Settings > Displays\n");
            }
        }

        SCStreamConfiguration *config = g_config = [[SCStreamConfiguration alloc] init];
        config.width = target.width;
        config.height = target.height;
        config.pixelFormat = kCVPixelFormatType_32BGRA;
        config.minimumFrameInterval = capture_interval(fps, target.hz);
        config.queueDepth = 4; // one is being drawn, one waits
        config.showsCursor = YES;
        g_display = displayID;
        g_arrivals = arrivals;
        g_keep[1] = [[WindfallFrameSink alloc] init];
        g_start_ms = now_ms();
        signal(SIGINT, SIG_IGN);
        signal(SIGTERM, SIG_IGN);
        signal(SIGHUP, SIG_IGN); // the Terminal window is closed
        dispatch_source_t sigterm = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGTERM, 0, queue);
        dispatch_source_set_event_handler(sigterm, ^{
          leave(0);
        });
        g_keep[5] = sigterm;
        dispatch_resume(sigterm);
        dispatch_source_t sighup = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGHUP, 0, queue);
        dispatch_source_set_event_handler(sighup, ^{
          leave(0);
        });
        g_keep[8] = sighup;
        dispatch_resume(sighup);
        dispatch_source_t sigint = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGINT, 0, queue);
        dispatch_source_set_event_handler(sigint, ^{
          const double secs = double(now_ms() - g_start_ms) / 1000.0;
          printf("\n%llu frames in %.0f s (%.1f fps average; macOS sends frames only when something changes)\n",
                 (unsigned long long)g_frames, secs, secs > 0 ? double(g_frames) / secs : 0.0);
          leave(0);
        });
        g_keep[3] = sigint;
        dispatch_resume(sigint);
        if (target.only && !target.capture_main) others_off();
        if (!(g_keep[2] = open_capture(50))) return others_on(), 1;
        printf("Mirroring display %u to the card at up to %g fps. Arrange it in System Settings > Displays.\n"
               "Ctrl-C to stop.\n",
               displayID, fps > 0 && fps < target.hz ? fps : double(target.hz));

        if (target.direct) { // looks for a program's frames: twenty times a second, and every millisecond while they come. Nothing here waits for macOS
            dispatch_source_t look = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, queue);
            dispatch_source_set_timer(look, DISPATCH_TIME_NOW, 50 * NSEC_PER_MSEC, 5 * NSEC_PER_MSEC);
            dispatch_source_set_event_handler(look, ^{
              bool waiting = false;
              const bool on = target.direct(target.cookie, g_alone, &g_shown, &waiting);
              const bool often = on || waiting, was = g_direct || g_yields;
              g_yields = waiting;
              if (often != was) {
                  if (often) dispatch_source_set_timer((dispatch_source_t)g_keep[6], DISPATCH_TIME_NOW, NSEC_PER_MSEC, 0);
                  else dispatch_source_set_timer((dispatch_source_t)g_keep[6], DISPATCH_TIME_NOW, 50 * NSEC_PER_MSEC, 5 * NSEC_PER_MSEC);
              }
              const bool changed = on != g_direct;
              g_direct = on;
              if (!often && was && g_newest.wake()) dispatch_async(queue, ^{ draw_newest(); });
              if (!changed) return;
              if (target.pointer && !on) {
                  target.pointer(target.cookie, false, 0, 0, nullptr);
                  dispatch_async(g_looks, ^{ g_at[0] = -1; }); // told anew the next time
              }
              config.minimumFrameInterval = on ? CMTimeMake(1, 1) : capture_interval(fps, target.hz); // few to come back to, meanwhile
              ++g_settling;
              [(SCStream *)g_keep[2] updateConfiguration:config completionHandler:^(NSError *e) {
                if (e) fprintf(stderr, "updateConfiguration: %s\n", e.localizedDescription.UTF8String);
                if (g_newest.wake()) dispatch_async(queue, ^{ draw_newest(); }); // the next picture is whole, too
                --g_settling;
              }];
              printf(on ? "  A program's own frames are on the monitor\n" : "  The desktop is back on the monitor\n");
              fflush(stdout);
            });
            g_keep[6] = look;
            g_looks = dispatch_queue_create("windfall.amdgpu.desktop.looks", urgent);
            look_displays(displayID);
            dispatch_source_t pointer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, g_looks);
            dispatch_source_set_timer(pointer, DISPATCH_TIME_NOW, 4 * NSEC_PER_MSEC, NSEC_PER_MSEC);
            dispatch_source_set_event_handler(pointer, ^{
              look_displays(displayID);
              if (target.pointer && g_direct) look_pointer();
            });
            g_keep[7] = pointer;
            dispatch_resume(pointer);
            dispatch_resume(look);
        }

        __block uint64_t lastShown = 0;
        __block bool warned = false;
        __block uint64_t lastFrames = 0, lastPixels = 0, lastTime = now_ms(), lastSubmits = 0;
        __block double lastGpuMs = 0;
        dispatch_source_t timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, queue);
        dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC), 5 * NSEC_PER_SEC,
                                  NSEC_PER_SEC / 10);
        dispatch_source_set_event_handler(timer, ^{
          const uint64_t t = now_ms(), dt = t - lastTime ? t - lastTime : 1;
          if (!g_heard && !warned) { // even a desktop that nothing changes on gets its first picture at once
              warned = true;
              fprintf(stderr, "macOS sends no picture of this display, so the monitor stays black. That happens after the Mac's display\n"
                              "slept. Log out and in again, or restart the Mac. Programs started with \"windfall-mac draw --direct\" show\n"
                              "their picture all the same.\n");
          }
          double gpuMs = 0;
          uint64_t submits = 0;
          if (g_gpu && target.gpu_stats) target.gpu_stats(target.cookie, &gpuMs, &submits);
          printf("  %.1f fps, %.1f MB/s to VRAM (%s), %llu frames so far", double(g_frames - lastFrames) * 1000.0 / dt,
                 double(g_pixels - lastPixels) * 4.0 / 1000.0 / dt, g_gpu ? "GPU DMA" : "CPU stores",
                 (unsigned long long)g_frames);
          if (g_gpu) printf("; GPU copies %.1f ms in %llu submissions", gpuMs - lastGpuMs, (unsigned long long)(submits - lastSubmits));
          if (g_cadence.late) printf("; %u late, %u refreshes left out, longest gap %.1f ms", g_cadence.late, g_cadence.missed, double(g_cadence.longest) / 1000.0);
          g_cadence.late = g_cadence.missed = 0, g_cadence.longest = 0;
          if (g_shown != lastShown) printf("; %.1f fps of a program's own frames", double(g_shown - lastShown) * 1000.0 / dt);
          printf("\n");
          fflush(stdout);
          lastShown = g_shown;
          lastFrames = g_frames;
          lastPixels = g_pixels;
          lastTime = t;
          lastGpuMs = gpuMs;
          lastSubmits = submits;
          if (target.seconds > 0 && double(t - g_start_ms) >= target.seconds * 1000.0) {
              const double secs = double(t - g_start_ms) / 1000.0;
              printf("\n%llu frames in %.0f s (%.1f fps average)\n", (unsigned long long)g_frames, secs,
                     secs > 0 ? double(g_frames) / secs : 0.0);
              leave(0);
          }
        });
        g_keep[4] = timer;
        g_start_ms = now_ms();
        dispatch_resume(timer);

        dispatch_main();
    }
}

} // namespace windfall_desktop
