// SPDX-License-Identifier: MIT
// A scheduled handler of `a` waits for an event that `b`, the queue's next command buffer, signals. Metal calls handlers apart from
// the queue's work, so b gets there. Each wait gives up after 3 seconds, so a queue that locks up fails and doesn't hang the test.
// clang -O2 -fobjc-arc -framework Metal -framework Foundation -framework IOSurface -framework CoreGraphics test_app_blocked.m -o test_app_blocked
#import <IOSurface/IOSurface.h>
#import <Metal/Metal.h>
#include <stdio.h>

enum { W = 1280, H = 720, TRIES = 5 };
static void draw(id<MTLCommandBuffer> c, id<MTLTexture> t) {
    MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture = t;
    pass.colorAttachments[0].loadAction = MTLLoadActionClear;
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    [[c renderCommandEncoderWithDescriptor:pass] endEncoding];
}
int main(void) {
    @autoreleasepool {
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        id<MTLCommandQueue> q = [d newCommandQueue];
        if (!q) return printf("FAIL no device\n"), 1;
        printf("device: %s\n", d.name.UTF8String);
        MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:W height:H mipmapped:NO];
        td.usage = MTLTextureUsageRenderTarget;
        td.storageMode = MTLStorageModePrivate;
        id<MTLTexture> plain[2] = {[d newTextureWithDescriptor:td], [d newTextureWithDescriptor:td]}, shared[2];
        td.storageMode = MTLStorageModeShared;
        for (int i = 0; i < 2; i++) {
            IOSurfaceRef s = IOSurfaceCreate((__bridge CFDictionaryRef) @{(id)kIOSurfaceWidth: @(W), (id)kIOSurfaceHeight: @(H),
                (id)kIOSurfaceBytesPerElement: @4, (id)kIOSurfacePixelFormat: @((uint32_t)'BGRA')});
            shared[i] = [d newTextureWithDescriptor:td iosurface:s plane:0];
        }
        const struct { const char *name; id<MTLTexture> __unsafe_unretained a, b; int ends; } cases[] = {
            {"a draws into an IOSurface, a signal in the middle of b", shared[0], shared[1], 0},
            {"a uses no IOSurface", plain[0], plain[1], 0},
            {"b draws into a's IOSurface", shared[0], shared[0], 0},
            {"the signal ends b", shared[0], shared[1], 1},
        };
        id<MTLSharedEvent> ev = [d newSharedEvent];
        __block uint64_t n = 0;
        int failed = 0;
        for (unsigned k = 0; k < sizeof cases / sizeof *cases; k++) {
            __block int stuck = 0;
            for (int i = 0; i < TRIES && !stuck; i++) @autoreleasepool {
                id<MTLCommandBuffer> a = [q commandBuffer], b = [q commandBuffer];
                const uint64_t now = ++n;
                [a addScheduledHandler:^(id<MTLCommandBuffer> c) { (void)c; stuck += ![ev waitUntilSignaledValue:now timeoutMS:3000]; }];
                draw(a, cases[k].a);
                if (cases[k].ends) draw(b, cases[k].b);
                [b encodeSignalEvent:ev value:now];
                if (!cases[k].ends) draw(b, cases[k].b);
                [a commit], [b commit];
                [a waitUntilCompleted], [b waitUntilCompleted];
            }
            printf("%s a handler that waits for the next command buffer: %s\n", stuck ? "FAIL" : "PASS", cases[k].name);
            failed += stuck != 0;
        }
        /* handlers come in order, once each. In ours, one may also wait for its own command buffer; Apple's isn't asked */
        const int waits = ![d.name hasPrefix:@"Apple"];
        __block int calls = 0, wrong = 0;
        for (int i = 0; i < 50; i++) @autoreleasepool {
            id<MTLCommandBuffer> c = [q commandBuffer];
            const int first = i * 2;
            [c addScheduledHandler:^(id<MTLCommandBuffer> b) {
                wrong += calls++ != first;
                if (waits) [b waitUntilCompleted], wrong += b.status != MTLCommandBufferStatusCompleted;
            }];
            [c addCompletedHandler:^(id<MTLCommandBuffer> b) {
                wrong += calls++ != first + 1;
                if (waits) [b waitUntilCompleted];
            }];
            draw(c, i & 1 ? shared[0] : plain[0]);
            [c commit];
            [c waitUntilCompleted];
        }
        printf("%s handlers in order: %d of 100 calls, %d wrong\n", wrong || calls != 100 ? "FAIL" : "PASS", calls, wrong);
        return failed || wrong || calls != 100;
    }
}
