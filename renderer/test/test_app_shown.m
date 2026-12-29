// SPDX-License-Identifier: MIT
// When is a drawable presented that a command buffer was given with -presentDrawable:? With Metal, as if that were one more scheduled
// handler: once those added before it and those of the queue's earlier command buffers have returned, and before its completed handlers.
// (With Metal's validation layer an M1 presents before the command buffer's own handler, and still after the earlier one's.)
// The queue's scheduled handlers are called in its order, also while a completed handler has not returned.
// The drawable is a stand-in that notes when it is presented, so there is no window.
// clang -O2 -fobjc-arc -framework Metal -framework Foundation -framework IOSurface -framework CoreGraphics test_app_shown.m -o test_app_shown
#import <IOSurface/IOSurface.h>
#import <Metal/Metal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

enum { W = 1920, H = 1080, TRIES = 20 };
static char seen[200]; /* what happened, in order */
static NSLock *lock;
static void note(const char *what) {
    [lock lock];
    strlcat(seen, seen[0] ? " " : "", sizeof seen), strlcat(seen, what, sizeof seen);
    [lock unlock];
}
static unsigned words(const char *s) {
    unsigned n = s[0] != 0;
    while (*s) n += *s++ == ' ';
    return n;
}
static unsigned notes(void) { /* how many so far */
    [lock lock];
    const unsigned n = words(seen);
    [lock unlock];
    return n;
}
@interface Shown : NSObject <MTLDrawable> { @public void (^_then)(id); }
@end
@implementation Shown
- (void)present { note("presented"); if (_then) _then(self); }
- (void)presentAtTime:(CFTimeInterval)t { (void)t; [self present]; }
- (void)presentAfterMinimumDuration:(CFTimeInterval)t { (void)t; [self present]; }
- (void)addPresentedHandler:(MTLDrawablePresentedHandler)b { (void)b; }
- (void)addPresentScheduledHandler:(id)b { _then = [b copy]; } /* Apple's command buffer waits for it */
- (CFTimeInterval)presentedTime { return 0; }
- (NSUInteger)drawableID { return 0; }
@end
static void draw(id<MTLCommandBuffer> c, id<MTLTexture> t) {
    MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture = t;
    pass.colorAttachments[0].loadAction = MTLLoadActionClear;
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    [[c renderCommandEncoderWithDescriptor:pass] endEncoding];
}
int main(void) {
    @autoreleasepool {
        lock = [NSLock new];
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        id<MTLCommandQueue> q = [d newCommandQueue];
        if (!q) return printf("FAIL no device\n"), 1;
        printf("device: %s\n", d.name.UTF8String);
        MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:W height:H mipmapped:NO];
        td.usage = MTLTextureUsageRenderTarget;
        td.storageMode = MTLStorageModePrivate;
        id<MTLTexture> plain = [d newTextureWithDescriptor:td];
        td.storageMode = MTLStorageModeShared;
        IOSurfaceRef s = IOSurfaceCreate((__bridge CFDictionaryRef) @{(id)kIOSurfaceWidth: @(W), (id)kIOSurfaceHeight: @(H),
            (id)kIOSurfaceBytesPerElement: @4, (id)kIOSurfacePixelFormat: @((uint32_t)'BGRA')});
        id<MTLTexture> into[2] = {plain, [d newTextureWithDescriptor:td iosurface:s plane:0]};
        enum { OWN, EARLIER, NONE, ORDER, HEARS };
        static const struct { const char *name, *want; } cases[] = {
            [OWN] = {"its own scheduled handler takes 50 ms", "scheduled presented completed"},
            [EARLIER] = {"the earlier command buffer's takes 50 ms", "scheduled presented"},
            [NONE] = {"no scheduled handler", "presented completed"},
            [ORDER] = {"both have one, and only the first uses the texture", "first second"},
            [HEARS] = {"the first's completed handler waits for the second's scheduled handler", "scheduled completed"},
        };
        int failed = 0;
        for (unsigned k = 0; k < 2 * sizeof cases / sizeof *cases; k++) {
            const unsigned kind = k / 2;
            char wrong[sizeof seen] = "";
            int bad = 0;
            for (int i = 0; i < TRIES; i++) @autoreleasepool {
                seen[0] = 0;
                id<MTLCommandBuffer> a = [q commandBuffer], b = [q commandBuffer];
                if (kind == OWN || kind == EARLIER) [a addScheduledHandler:^(id<MTLCommandBuffer> c) { (void)c; usleep(50000), note("scheduled"); }];
                if (kind == ORDER) {
                    [a addScheduledHandler:^(id<MTLCommandBuffer> c) { (void)c; note("first"); }];
                    [b addScheduledHandler:^(id<MTLCommandBuffer> c) { (void)c; note("second"); }];
                } else if (kind == HEARS) {
                    dispatch_semaphore_t told = dispatch_semaphore_create(0);
                    [b addScheduledHandler:^(id<MTLCommandBuffer> c) { (void)c; note("scheduled"), dispatch_semaphore_signal(told); }];
                    [a addCompletedHandler:^(id<MTLCommandBuffer> c) {
                        (void)c;
                        note(dispatch_semaphore_wait(told, dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC)) ? "stuck" : "completed");
                    }];
                } else [kind == EARLIER ? b : a presentDrawable:[Shown new]];
                if (kind < ORDER && kind != EARLIER) [a addCompletedHandler:^(id<MTLCommandBuffer> c) { (void)c; note("completed"); }];
                draw(a, into[k & 1]), draw(b, kind >= ORDER ? plain : into[k & 1]);
                [a commit], [b commit];
                [a waitUntilCompleted], [b waitUntilCompleted];
                for (int ms = 0; ms < 2000 && notes() < words(cases[kind].want); ms++) usleep(1000);
                [lock lock];
                if (strcmp(seen, cases[kind].want)) bad++, strlcpy(wrong, seen, sizeof wrong);
                [lock unlock];
            }
            printf("%s %s, %s: %d of %d wrong%s%s\n", bad ? "FAIL" : "PASS", cases[kind].name, k & 1 ? "an IOSurface" : "no IOSurface", bad,
                   TRIES, bad ? ": " : "", wrong);
            failed += bad != 0;
        }
        return failed != 0;
    }
}
