// SPDX-License-Identifier: MIT
// What the app writes after a command buffer's commit, before the event that it waits for, whoever signals that; and heaps
// that get another buffer between two encoders. Prints PASS or FAIL for each case:
// clang -fobjc-arc -O2 -framework Metal -framework Foundation -framework CoreGraphics test_app_events.m -o events && windfall-mac draw ./events
#import <Metal/Metal.h>
#import <Foundation/Foundation.h>
#define N 65536
#define ROUNDS 30
static id<MTLDevice> d; static id<MTLComputePipelineState> ps, far;
static id<MTLBuffer> buf(void) { return [d newBufferWithLength:N * 4 options:MTLResourceStorageModeShared]; }
static void fill(id<MTLBuffer> b, uint32_t v) { uint32_t *p = b.contents; for (uint32_t i = 0; i < N; i++) p[i] = v; }
static int wrong(id<MTLBuffer> b, uint32_t v) { int n = 0; const uint32_t *p = b.contents; for (uint32_t i = 0; i < N; i++) n += p[i] != v; return n; }
static void say(const char *n, int bad) { printf("%s %s: %d words wrong\n", bad ? "FAIL" : "PASS", n, bad); }
static id<MTLCommandBuffer> copy(id<MTLCommandQueue> q, id<MTLBuffer> in, id<MTLBuffer> out, id<MTLEvent> wait, id<MTLEvent> signal, uint64_t v) {
    id<MTLCommandBuffer> c = [q commandBuffer];
    if (wait) [c encodeWaitForEvent:wait value:v];
    if (in) {
        id<MTLComputeCommandEncoder> k = [c computeCommandEncoder];
        [k setComputePipelineState:ps]; [k setBuffer:in offset:0 atIndex:0]; [k setBuffer:out offset:0 atIndex:1];
        [k dispatchThreads:MTLSizeMake(N, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)]; [k endEncoding];
    }
    if (signal) [c encodeSignalEvent:signal value:v];
    [c commit];
    return c;
}
int main(void) { @autoreleasepool {
    setvbuf(stdout, NULL, _IOLBF, 0);
    d = MTLCreateSystemDefaultDevice(); printf("%s\n", d.name.UTF8String);
    id<MTLCommandQueue> q = [d newCommandQueue], q2 = [d newCommandQueue], q3 = [d newCommandQueue];
    NSError *err = nil;
    id<MTLLibrary> l = [d newLibraryWithSource:@"#include <metal_stdlib>\nusing namespace metal;\nstruct A { device const uint *p; };\n"
        "kernel void cp(device const uint *a [[buffer(0)]], device uint *b [[buffer(1)]], uint i [[thread_position_in_grid]]) { b[i] = a[i]; }\n"
        "kernel void far(constant A &a [[buffer(0)]], device uint *b [[buffer(1)]], uint i [[thread_position_in_grid]]) { b[i] = a.p[i]; }" options:nil error:&err];
    if (!l) { printf("FAIL %s\n", err.description.UTF8String); return 1; }
    ps = [d newComputePipelineStateWithFunction:[l newFunctionWithName:@"cp"] error:&err]; far = [d newComputePipelineStateWithFunction:[l newFunctionWithName:@"far"] error:&err];
    /* In each: the reader is committed, another command buffer reads the same memory, then the app writes and lets the reader go */
    for (int shared = 1; shared >= 0; shared--) { /* a command buffer committed after the write signals it */
        id<MTLEvent> e = shared ? [d newSharedEvent] : [d newEvent]; id<MTLBuffer> a = buf(), o = buf(), o2 = buf(); int bad = 0;
        for (uint32_t r = 1; r <= ROUNDS; r++) {
            fill(a, 1000 + r); id<MTLCommandBuffer> w = copy(q, a, o, e, nil, r);
            [copy(q2, a, o2, nil, nil, 0) waitUntilCompleted];
            fill(a, 2000 + r); copy(q2, nil, nil, nil, e, r); [w waitUntilCompleted]; bad += wrong(o, 2000 + r);
        }
        say(shared ? "signaled by a later command buffer" : "the same, an event that isn't shared", bad);
    }
    { /* a command buffer committed before signals it, which itself waits for the app */
        id<MTLSharedEvent> f = [d newSharedEvent], e = [d newSharedEvent]; id<MTLBuffer> a = buf(), o = buf(), o2 = buf(); int bad = 0;
        for (uint32_t r = 1; r <= ROUNDS; r++) {
            fill(a, 1000 + r); copy(q2, nil, nil, f, e, r); id<MTLCommandBuffer> w = copy(q, a, o, e, nil, r);
            [copy(q3, a, o2, nil, nil, 0) waitUntilCompleted];
            fill(a, 2000 + r); f.signaledValue = r; [w waitUntilCompleted]; bad += wrong(o, 2000 + r);
        }
        say("signaled by one that waits for the app", bad);
    }
    { /* the same, but the wait is in an empty command buffer before the one that signals */
        id<MTLSharedEvent> f = [d newSharedEvent], e = [d newSharedEvent]; id<MTLBuffer> a = buf(), o = buf(), o2 = buf(); int bad = 0;
        for (uint32_t r = 1; r <= ROUNDS; r++) {
            fill(a, 1000 + r); copy(q2, nil, nil, f, nil, r); copy(q2, nil, nil, nil, e, r); id<MTLCommandBuffer> w = copy(q, a, o, e, nil, r);
            [copy(q3, a, o2, nil, nil, 0) waitUntilCompleted];
            fill(a, 2000 + r); f.signaledValue = r; [w waitUntilCompleted]; bad += wrong(o, 2000 + r);
        }
        say("... through a queue", bad);
    }
    { /* behind an empty command buffer that waits for the app */
        id<MTLSharedEvent> f = [d newSharedEvent]; id<MTLBuffer> a = buf(), o = buf(), o2 = buf(); int bad = 0;
        for (uint32_t r = 1; r <= ROUNDS; r++) {
            fill(a, 1000 + r); copy(q, nil, nil, f, nil, r); id<MTLCommandBuffer> w = copy(q, a, o, nil, nil, 0);
            [copy(q3, a, o2, nil, nil, 0) waitUntilCompleted];
            fill(a, 2000 + r); f.signaledValue = r; [w waitUntilCompleted]; bad += wrong(o, 2000 + r);
        }
        say("behind an empty one that waits for the app", bad);
    }
    { /* a heap used by two encoders of a command buffer, and written between two command buffers */
        MTLHeapDescriptor *hd = [MTLHeapDescriptor new]; hd.size = 64 << 20; hd.storageMode = MTLStorageModeShared; id<MTLHeap> h = [d newHeapWithDescriptor:hd];
        int bad = 0, late = 0; NSMutableArray *all = [NSMutableArray array]; id<MTLBuffer> o = buf(), o2 = buf(), o3 = buf();
        for (uint32_t r = 1; r <= ROUNDS; r++) {
            id<MTLCommandBuffer> c = [q commandBuffer]; id<MTLBuffer> outs[3] = {o, o2, o3}, in = nil;
            for (int i = 0; i < 3; i++) {
                if (i < 2) { in = [h newBufferWithLength:N * 4 options:MTLResourceStorageModeShared]; [all addObject:in]; fill(in, 10 * r + (uint32_t)i); }
                uint64_t at = in.gpuAddress; id<MTLComputeCommandEncoder> k = [c computeCommandEncoder];
                [k setComputePipelineState:far]; [k useHeap:h]; [k setBytes:&at length:8 atIndex:0]; [k setBuffer:outs[i] offset:0 atIndex:1];
                [k dispatchThreads:MTLSizeMake(N, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)]; [k endEncoding];
            }
            [c commit]; [c waitUntilCompleted]; bad += wrong(o, 10 * r) + wrong(o2, 10 * r + 1) + wrong(o3, 10 * r + 1);
            fill(in, 7000 + r); c = [q commandBuffer]; uint64_t at = in.gpuAddress; id<MTLComputeCommandEncoder> k = [c computeCommandEncoder];
            [k setComputePipelineState:far]; [k useHeap:h]; [k setBytes:&at length:8 atIndex:0]; [k setBuffer:o offset:0 atIndex:1];
            [k dispatchThreads:MTLSizeMake(N, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)]; [k endEncoding]; [c commit]; [c waitUntilCompleted]; late += wrong(o, 7000 + r);
        }
        say("a heap that gets another buffer between encoders", bad); say("a heap's buffer written between command buffers", late);
    }
    printf("done\n");
} return 0; }
