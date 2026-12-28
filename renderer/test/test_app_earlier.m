// SPDX-License-Identifier: MIT
// Two command buffers committed at once: `a` has slow work and draws a numbered picture into an IOSurface, and the renderer may
// still be bringing that back while `b` runs. A signal in the middle of b says that a is done, so its picture must be there.
// And a wait for b from a dispatch queue's block, which may run on a thread that just ran b, must not end before b's picture.
// clang -O2 -fobjc-arc -framework Metal -framework Foundation -framework IOSurface -framework CoreGraphics test_app_earlier.m -o test_app_earlier
#import <IOSurface/IOSurface.h>
#import <Metal/Metal.h>
#include <stdio.h>
#include <unistd.h>

static NSString *const source =
    @"#include <metal_stdlib>\nusing namespace metal;\n"
     "kernel void work(device uint *b [[buffer(0)]], constant uint &n [[buffer(1)]], uint i [[thread_position_in_grid]]) {"
     "  uint h = b[i]; for (uint k = 0; k < n; k++) h = h * 1664525 + k; b[i] = h; }";
enum { W = 1280, H = 720, TRIES = 20 };
static id<MTLComputePipelineState> work;
static id<MTLBuffer> load;
static void slow(id<MTLCommandBuffer> c, uint32_t loops) {
    id<MTLComputeCommandEncoder> en = [c computeCommandEncoder];
    [en setComputePipelineState:work];
    [en setBuffer:load offset:0 atIndex:0];
    [en setBytes:&loops length:4 atIndex:1];
    [en dispatchThreads:MTLSizeMake(1 << 18, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
    [en endEncoding];
}
static void draw(id<MTLCommandBuffer> c, id<MTLTexture> t, uint32_t n) {
    MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture = t;
    pass.colorAttachments[0].loadAction = MTLLoadActionClear;
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    pass.colorAttachments[0].clearColor = MTLClearColorMake(0, (n >> 8 & 255) / 255.0, (n & 255) / 255.0, 1);
    [[c renderCommandEncoderWithDescriptor:pass] endEncoding];
}
static int holds(IOSurfaceRef s, uint32_t n) { /* its last texel, too */
    const uint8_t *m = IOSurfaceGetBaseAddress(s);
    const uint32_t *end = (const uint32_t *)(m + (size_t)(H - 1) * IOSurfaceGetBytesPerRow(s)) + W - 1;
    return (*(const uint32_t *)m & 0xffffff) == n && (*end & 0xffffff) == n;
}
int main(void) {
    @autoreleasepool {
        NSError *e = nil;
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        id<MTLCommandQueue> q = [d newCommandQueue];
        id<MTLLibrary> l = [d newLibraryWithSource:source options:nil error:&e];
        work = l ? [d newComputePipelineStateWithFunction:[l newFunctionWithName:@"work"] error:&e] : nil;
        printf("device: %s\n", d.name.UTF8String);
        if (!work) return printf("FAIL %s\n", e.description.UTF8String), 1;
        load = [d newBufferWithLength:1 << 20 options:MTLResourceStorageModePrivate];
        MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:W height:H mipmapped:NO];
        td.usage = MTLTextureUsageRenderTarget;
        td.storageMode = MTLStorageModeShared;
        static IOSurfaceRef surface[2]; /* a block can't take an array */
        id<MTLTexture> pic[2];
        for (int i = 0; i < 2; i++) {
            surface[i] = IOSurfaceCreate((__bridge CFDictionaryRef) @{(id)kIOSurfaceWidth: @(W), (id)kIOSurfaceHeight: @(H),
                (id)kIOSurfaceBytesPerElement: @4, (id)kIOSurfacePixelFormat: @((uint32_t)'BGRA')});
            pic[i] = [d newTextureWithDescriptor:td iosurface:surface[i] plane:0];
        }
        id<MTLSharedEvent> ev = [d newSharedEvent];
        dispatch_queue_t app = dispatch_queue_create("app", NULL);
        int early = 0, late = 0, shortened = 0;
        uint32_t n = 0;
        for (int i = 0; i < TRIES; i++) @autoreleasepool {
            id<MTLCommandBuffer> a = [q commandBuffer], b = [q commandBuffer];
            slow(a, 20000), draw(a, pic[0], ++n);
            [b encodeSignalEvent:ev value:n];
            slow(b, 10);
            [a commit], [b commit];
            if (![ev waitUntilSignaledValue:n timeoutMS:5000]) late++;
            else if (!holds(surface[0], n)) early++;
            [b waitUntilCompleted];
        }
        printf("%s a signal in the middle: %d of %d before the earlier picture, %d never\n", early || late ? "FAIL" : "PASS", early, TRIES, late);
        for (int i = 0; i < TRIES; i++) @autoreleasepool {
            id<MTLCommandBuffer> a = [q commandBuffer], b = [q commandBuffer];
            const uint32_t now = ++n;
            __block int right = 0;
            slow(a, 20000), draw(a, pic[0], now), draw(b, pic[1], now);
            dispatch_async(app, ^{ [a commit], [b commit]; });
            usleep(1000);
            dispatch_async(app, ^{ [b waitUntilCompleted], right = b.status == MTLCommandBufferStatusCompleted && holds(surface[1], now); });
            dispatch_sync(app, ^{ });
            shortened += !right;
            [b waitUntilCompleted];
        }
        printf("%s a wait in a dispatch queue's block: %d of %d ended too early\n", shortened ? "FAIL" : "PASS", shortened, TRIES);
        return early || late || shortened;
    }
}
