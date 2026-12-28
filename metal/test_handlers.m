// SPDX-License-Identifier: MIT
// Completion handlers: a commit doesn't wait for the card because of them, they run once each, in order, after the work is done
// and before waitUntilCompleted returns, and they may use Metal themselves.
// clang -O2 -fobjc-arc -framework Metal -framework Foundation -framework CoreGraphics test_handlers.m -o test_handlers
// test_handlers [part of the device's name, default NVIDIA]
#import <Metal/Metal.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static NSString *const source =
    @"#include <metal_stdlib>\nusing namespace metal;\n"
     "kernel void add(device uint *a [[buffer(0)]], constant uint &n [[buffer(1)]], uint i [[thread_position_in_grid]]) { a[i] += n; }\n"
     "kernel void spin(device uint *a [[buffer(0)]], constant uint &n [[buffer(1)]], uint i [[thread_position_in_grid]]) {"
     " uint x = a[i]; for (uint k = 0; k < n; k++) x = x * 1664525 + 1013904223; a[i] = x; }\n";
enum { N = 65536 };
static id<MTLDevice> dev;
static id<MTLCommandQueue> queue;
static id<MTLComputePipelineState> add, spin;
static int failed;
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
static void check(int ok, NSString *what) { printf("%s  %s\n", ok ? "PASS" : "FAIL", what.UTF8String); fflush(stdout); failed += !ok; }
static void encode(id<MTLCommandBuffer> c, id<MTLComputePipelineState> p, id<MTLBuffer> b, uint32_t n) {
    id<MTLComputeCommandEncoder> e = [c computeCommandEncoder];
    [e setComputePipelineState:p]; [e setBuffer:b offset:0 atIndex:0]; [e setBytes:&n length:4 atIndex:1];
    [e dispatchThreads:MTLSizeMake(N, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)]; [e endEncoding];
}
static void copy(id<MTLCommandBuffer> c, id<MTLBuffer> from, id<MTLBuffer> to) {
    id<MTLBlitCommandEncoder> e = [c blitCommandEncoder];
    [e copyFromBuffer:from sourceOffset:0 toBuffer:to destinationOffset:0 size:N * 4]; [e endEncoding];
}
static id<MTLBuffer> zeros(void) {
    id<MTLBuffer> b = [dev newBufferWithLength:N * 4 options:MTLResourceStorageModePrivate];
    id<MTLCommandBuffer> c = [queue commandBuffer]; id<MTLBlitCommandEncoder> e = [c blitCommandEncoder];
    [e fillBuffer:b range:NSMakeRange(0, N * 4) value:0]; [e endEncoding]; [c commit]; [c waitUntilCompleted];
    return b;
}
static BOOL all(id<MTLBuffer> b, uint32_t v) {
    const uint32_t *p = b.contents;
    for (int i = 0; i < N; i++) if (p[i] != v) return NO;
    return YES;
}

int main(int argc, char **argv) {
    @autoreleasepool {
        const char *name = argc > 1 ? argv[1] : "NVIDIA";
        for (id<MTLDevice> d in MTLCopyAllDevices()) if (strstr(d.name.UTF8String, name)) dev = d;
        if (!dev) { printf("no device\n"); return 2; }
        printf("%s\n", dev.name.UTF8String);
        queue = [dev newCommandQueue];
        id<MTLLibrary> lib = [dev newLibraryWithSource:source options:nil error:nil];
        add = [dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"add"] error:nil];
        spin = [dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"spin"] error:nil];
        if (!add || !spin) { printf("no pipelines\n"); return 2; }
        id<MTLBuffer> a = zeros();
        id<MTLBuffer> out = [dev newBufferWithLength:N * 4 options:MTLResourceStorageModeShared];

        /* commit returns while the card works */
        { encode([queue commandBuffer], spin, a, 1);
          double work = 0, held = 1;
          for (int r = 0; r < 3; r++) { __block MTLCommandBufferStatus seen = 0; __block double end = 0;
            id<MTLCommandBuffer> c = [queue commandBuffer]; encode(c, spin, a, 3000000);
            [c addCompletedHandler:^(id<MTLCommandBuffer> d) { seen = d.status; end = now(); }];
            double t0 = now(); [c commit]; double t1 = now(); [c waitUntilCompleted];
            if (seen != MTLCommandBufferStatusCompleted) check(0, @"the handler sees the status completed, before waitUntilCompleted returns");
            if (r) { work = end - t0; held = MIN(held, t1 - t0); } }
          check(held < work / 4, [NSString stringWithFormat:@"commit with a handler returns at once: %.2f ms, the work takes %.2f ms", held * 1e3, work * 1e3]); }

        /* order, once each, and the work done: parts that stay on the card and parts that are read back, mixed */
        { a = zeros(); enum { K = 300 }; __block int next = 0, wrong = 0, stale = 0; id<MTLCommandBuffer> last;
          for (uint32_t i = 0; i < K; i++) @autoreleasepool {
            id<MTLCommandBuffer> c = [queue commandBuffer]; encode(c, add, a, 1);
            id<MTLBuffer> r = i % 7 == 3 ? [dev newBufferWithLength:N * 4 options:MTLResourceStorageModeShared] : nil;
            if (r) copy(c, a, r);
            [c addCompletedHandler:^(id<MTLCommandBuffer> d) { wrong += next++ != (int)i || d.status != MTLCommandBufferStatusCompleted; if (r) stale += !all(r, i + 1); }];
            [c addCompletedHandler:^(id<MTLCommandBuffer> d) { wrong += next != (int)i + 1; }];
            [c commit]; last = c; }
          [last waitUntilCompleted];
          check(next == K && !wrong && !stale, [NSString stringWithFormat:@"%d of %d handlers in order, %d out of order, %d with old data", next, K, wrong, stale]); }

        /* three frames in flight, as apps do it */
        { a = zeros(); dispatch_semaphore_t s = dispatch_semaphore_create(3); __block _Atomic int flying = 0, most = 0; int lost = 0;
          for (int i = 0; i < 200 && !lost; i++) @autoreleasepool {
            lost = dispatch_semaphore_wait(s, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)) != 0;
            int f = atomic_fetch_add(&flying, 1) + 1; if (f > most) most = f;
            id<MTLCommandBuffer> c = [queue commandBuffer]; encode(c, add, a, 2);
            [c addCompletedHandler:^(id<MTLCommandBuffer> d) { atomic_fetch_sub(&flying, 1); dispatch_semaphore_signal(s); }]; [c commit]; }
          id<MTLCommandBuffer> c = [queue commandBuffer]; copy(c, a, out); [c commit]; [c waitUntilCompleted];
          check(!lost && most <= 3 && all(out, 400), [NSString stringWithFormat:@"three frames in flight (at most %d), 200 frames, the right sum", most]); }

        /* a handler that commits and waits itself */
        { a = zeros(); dispatch_semaphore_t s = dispatch_semaphore_create(0); __block int ok = 0; id<MTLBuffer> b = a;
          id<MTLCommandBuffer> c = [queue commandBuffer]; encode(c, add, a, 5);
          [c addCompletedHandler:^(id<MTLCommandBuffer> d) {
            id<MTLCommandBuffer> e = [queue commandBuffer]; encode(e, add, b, 6); [e addCompletedHandler:^(id<MTLCommandBuffer> f) { ok++; }]; [e commit]; [e waitUntilCompleted];
            id<MTLCommandBuffer> g = [queue commandBuffer]; copy(g, b, out); [g commit]; [g waitUntilCompleted]; ok += all(out, 11) * 10; dispatch_semaphore_signal(s); }];
          [c commit];
          const int in = !dispatch_semaphore_wait(s, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC));
          c = [queue commandBuffer]; [c addCompletedHandler:^(id<MTLCommandBuffer> d) { }]; encode(c, add, a, 1); [c commit]; [c waitUntilCompleted];
          check(in && ok == 11, @"a handler commits work of its own and waits for it"); }

        /* many threads, each with a queue */
        { enum { T = 8, K = 60 }; __block _Atomic int ran = 0, bad = 0;
          dispatch_apply(T, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^(size_t t) { @autoreleasepool {
            id<MTLCommandQueue> q = [dev newCommandQueue]; id<MTLBuffer> p = [dev newBufferWithLength:N * 4 options:MTLResourceStorageModePrivate], r = [dev newBufferWithLength:N * 4 options:MTLResourceStorageModeShared];
            id<MTLCommandBuffer> c = [q commandBuffer]; id<MTLBlitCommandEncoder> e = [c blitCommandEncoder]; [e fillBuffer:p range:NSMakeRange(0, N * 4) value:0]; [e endEncoding]; [c commit];
            for (int i = 0; i < K; i++) @autoreleasepool { c = [q commandBuffer]; encode(c, add, p, (uint32_t)t + 1); [c addCompletedHandler:^(id<MTLCommandBuffer> d) { atomic_fetch_add(&ran, 1); }]; [c commit]; if (i % 9 == 0) [c waitUntilCompleted]; }
            c = [q commandBuffer]; copy(c, p, r); [c commit]; [c waitUntilCompleted]; if (!all(r, (uint32_t)(t + 1) * K)) atomic_fetch_add(&bad, 1); } });
          for (int i = 0; i < 1000 && ran < T * K; i++) usleep(1000);
          check(ran == T * K && !bad, [NSString stringWithFormat:@"8 threads: %d of %d handlers, %d wrong sums", ran, T * K, bad]); }
        printf("%d failed\n", failed);
    }
    return failed != 0;
}
