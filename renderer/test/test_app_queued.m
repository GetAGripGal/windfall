// SPDX-License-Identifier: MIT
// Buffers that the app writes while other command buffers are queued: each has to see what was written before its commit,
// or before the event that it waits for. Prints PASS or FAIL for each case:
// clang -fobjc-arc -O2 -framework Metal -framework Foundation -framework CoreGraphics test_app_queued.m -o queued && windfall-mac draw ./queued
#import <Metal/Metal.h>
#import <Foundation/Foundation.h>
#define N 262144
static id<MTLDevice> d; static id<MTLCommandQueue> q; static id<MTLComputePipelineState> ps, slow;
static id<MTLCommandBuffer> copy(id<MTLBuffer> in, id<MTLBuffer> out, id<MTLSharedEvent> e, uint64_t wait, int busy) {
    id<MTLCommandBuffer> c = [q commandBuffer];
    if (e) [c encodeWaitForEvent:e value:wait];
    id<MTLComputeCommandEncoder> k = [c computeCommandEncoder];
    if (busy) { [k setComputePipelineState:slow]; [k setBuffer:out offset:0 atIndex:1]; [k dispatchThreads:MTLSizeMake(N, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)]; }
    [k setComputePipelineState:ps]; [k setBuffer:in offset:0 atIndex:0]; [k setBuffer:out offset:0 atIndex:1];
    [k dispatchThreads:MTLSizeMake(N, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)]; [k endEncoding];
    return c;
}
static int wrong(id<MTLBuffer> b, uint32_t from, uint32_t to, uint32_t v) { int n = 0; const uint32_t *p = b.contents; for (uint32_t i = from; i < to; i++) n += p[i] != v; return n; }
static void fill(uint32_t *p, uint32_t from, uint32_t to, uint32_t v) { for (uint32_t i = from; i < to; i++) p[i] = v; }
static void say(const char *n, int bad) { printf("%s %s: %d words wrong\n", bad ? "FAIL" : "PASS", n, bad); }
int main(void) { @autoreleasepool {
    setvbuf(stdout, NULL, _IOLBF, 0);
    d = MTLCreateSystemDefaultDevice(); printf("%s\n", d.name.UTF8String); q = [d newCommandQueue];
    NSError *err = nil;
    id<MTLLibrary> l = [d newLibraryWithSource:@"#include <metal_stdlib>\nusing namespace metal;\n"
        "kernel void cp(device const uint *a [[buffer(0)]], device uint *b [[buffer(1)]], uint i [[thread_position_in_grid]]) { b[i] = a[i]; }\n"
        "kernel void sl(device uint *b [[buffer(1)]], uint i [[thread_position_in_grid]]) { uint x = i | 1; for (int k = 0; k < 3000; k++) x = x * 1664525 + 1013904223; b[i] = x; }" options:nil error:&err];
    if (!l) { printf("FAIL %s\n", err.description.UTF8String); return 1; }
    ps = [d newComputePipelineStateWithFunction:[l newFunctionWithName:@"cp"] error:&err]; slow = [d newComputePipelineStateWithFunction:[l newFunctionWithName:@"sl"] error:&err];
    const MTLResourceOptions sh = MTLResourceStorageModeShared;
    { /* three frames in flight, a part of one buffer each, written right before its commit */
        id<MTLBuffer> in = [d newBufferWithLength:N * 4 options:sh]; uint32_t *p = in.contents; int bad = 0;
        dispatch_semaphore_t s = dispatch_semaphore_create(3); id<MTLBuffer> outs[3]; id<MTLCommandBuffer> last[3] = {0}; uint32_t want[3];
        for (int i = 0; i < 3; i++) outs[i] = [d newBufferWithLength:N * 4 options:sh];
        for (uint32_t f = 0; f < 120; f++) {
            const int i = f % 3; dispatch_semaphore_wait(s, DISPATCH_TIME_FOREVER);
            [last[i] waitUntilCompleted]; if (last[i]) bad += wrong(outs[i], i * (N / 3), (i + 1) * (N / 3), want[i]);
            fill(p, i * (N / 3), (i + 1) * (N / 3), want[i] = f + 1);
            id<MTLCommandBuffer> c = copy(in, outs[i], nil, 0, f % 7 == 0); [c addCompletedHandler:^(id<MTLCommandBuffer> x) { (void)x; dispatch_semaphore_signal(s); }]; [c commit]; last[i] = c;
        }
        for (int i = 0; i < 3; i++) [last[i] waitUntilCompleted];
        say("three frames in flight", bad);
    }
    { /* the second waits for an event: written after both commits, before the signal */
        int bad = 0, bad2 = 0;
        id<MTLBuffer> a = [d newBufferWithLength:N * 4 options:sh], b = [d newBufferWithLength:N * 4 options:sh], o = [d newBufferWithLength:N * 4 options:sh], o1 = [d newBufferWithLength:N * 4 options:sh], o2 = [d newBufferWithLength:N * 4 options:sh];
        id<MTLSharedEvent> e = [d newSharedEvent];
        for (uint32_t r = 1; r <= 40; r++) {
            fill(a.contents, 0, N, 1000 + r); fill(b.contents, 0, N, 2000 + r);
            id<MTLCommandBuffer> c0 = copy(a, o, nil, 0, 1), c00 = copy(b, o, nil, 0, 0), c1 = copy(a, o1, e, r, 0), c2 = copy(b, o2, nil, 0, 0);
            [c0 commit]; [c00 commit]; [c1 commit]; [c2 commit]; [c00 waitUntilCompleted];
            fill(a.contents, 0, N, 3000 + r); fill(b.contents, 0, N, 4000 + r); e.signaledValue = r;
            [c2 waitUntilCompleted]; bad += wrong(o1, 0, N, 3000 + r); bad2 += wrong(o2, 0, N, 4000 + r);
        }
        say("after an event", bad); say("queued behind one that waits for an event", bad2);
    }
    { /* what the card wrote, changed by the app, read again, with others queued */
        int bad = 0; id<MTLBuffer> a = [d newBufferWithLength:N * 4 options:sh], b = [d newBufferWithLength:N * 4 options:sh], o = [d newBufferWithLength:N * 4 options:sh];
        for (uint32_t r = 1; r <= 40; r++) {
            fill(a.contents, 0, N, r); id<MTLCommandBuffer> c = copy(a, b, nil, 0, 0), c2 = copy(b, o, nil, 0, 0); [c commit]; [c2 commit]; [c2 waitUntilCompleted]; bad += wrong(o, 0, N, r);
            fill(b.contents, 100, 200, 77); c = copy(b, o, nil, 0, 0); c2 = copy(a, b, nil, 0, 0); [c commit]; [c2 commit]; [c waitUntilCompleted]; bad += wrong(o, 100, 200, 77) + wrong(o, 200, N, r); [c2 waitUntilCompleted]; bad += wrong(b, 0, N, r);
        }
        say("the card's results, changed by the app", bad);
    }
    { /* memory of the app's own */
        int bad = 0; void *m = NULL; posix_memalign(&m, 16384, N * 4); id<MTLBuffer> a = [d newBufferWithBytesNoCopy:m length:N * 4 options:sh deallocator:nil], o[2] = {[d newBufferWithLength:N * 4 options:sh], [d newBufferWithLength:N * 4 options:sh]};
        for (uint32_t r = 1; r <= 60; r++) {
            fill(m, 0, N, r); id<MTLCommandBuffer> c = copy(a, o[0], nil, 0, 0), c2 = copy(a, o[1], nil, 0, 0); [c commit]; [c2 commit]; [c2 waitUntilCompleted]; bad += wrong(o[0], 0, N, r) + wrong(o[1], 0, N, r);
        }
        say("memory of the app's own", bad);
    }
    { /* private at first, then uploaded through a shared one that is used again */
        int bad = 0; id<MTLBuffer> s = [d newBufferWithLength:N * 4 options:sh], p = [d newBufferWithLength:N * 4 options:MTLResourceStorageModePrivate], o = [d newBufferWithLength:N * 4 options:sh];
        for (uint32_t r = 1; r <= 60; r++) {
            fill(s.contents, 0, N, r); id<MTLCommandBuffer> c = [q commandBuffer]; id<MTLBlitCommandEncoder> bl = [c blitCommandEncoder]; [bl copyFromBuffer:s sourceOffset:0 toBuffer:p destinationOffset:0 size:N * 4]; [bl endEncoding]; id<MTLCommandBuffer> c2 = copy(p, o, nil, 0, 0); [c commit]; [c2 commit]; [c2 waitUntilCompleted]; bad += wrong(o, 0, N, r);
        }
        say("uploads", bad);
    }
    printf("done\n");
} return 0; }
