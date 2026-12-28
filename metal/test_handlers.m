// SPDX-License-Identifier: MIT
// Completion handlers: a commit doesn't wait for the card because of them, they run once each, in order, after the work is done
// and before waitUntilCompleted returns, and they may use Metal themselves.
// clang -O2 -fobjc-arc -framework Metal -framework Foundation -framework CoreGraphics test_handlers.m -o test_handlers
// test_handlers [part of the device's name, default NVIDIA] [stop]: stop ends with a kernel that the card stops at
#import <Metal/Metal.h>
#include <mach/mach.h>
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

        /* a handler that commits */
        { a = zeros(); dispatch_semaphore_t s = dispatch_semaphore_create(0); __block int ok = 0; id<MTLBuffer> b = a;
          id<MTLCommandBuffer> c = [queue commandBuffer]; encode(c, add, a, 5);
          [c addCompletedHandler:^(id<MTLCommandBuffer> d) {
            id<MTLCommandBuffer> e = [queue commandBuffer]; encode(e, add, b, 6); copy(e, b, out); [e addCompletedHandler:^(id<MTLCommandBuffer> f) { ok += all(out, 11); dispatch_semaphore_signal(s); }]; [e commit]; ok += 10; }];
          [c commit];
          const int in = !dispatch_semaphore_wait(s, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC));
          check(in && ok == 11, @"a handler commits work of its own, whose handler comes after it"); }

        /* a queue's handler that waits for another queue's, committed later: with a kernel, and with only a copy */
        for (int kernel = 1; kernel >= 0; kernel--) { __block int waited = 0; int ends = 0; id<MTLCommandQueue> other = [dev newCommandQueue]; a = zeros();
          for (int r = 0; r < 20; r++) { dispatch_semaphore_t s = dispatch_semaphore_create(0), end = dispatch_semaphore_create(0); id<MTLBuffer> z = zeros(); /* before c: it waits */
            id<MTLCommandBuffer> c = [queue commandBuffer]; encode(c, add, a, 1);
            [c addCompletedHandler:^(id<MTLCommandBuffer> d) { waited += !dispatch_semaphore_wait(s, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC)); dispatch_semaphore_signal(end); }]; [c commit];
            id<MTLCommandBuffer> e = [other commandBuffer]; if (kernel) encode(e, add, z, 1); else copy(e, z, out);
            [e addCompletedHandler:^(id<MTLCommandBuffer> d) { dispatch_semaphore_signal(s); }]; [e commit];
            ends += !dispatch_semaphore_wait(end, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)); if (waited != r + 1) break; }
          check(waited == 20 && ends == 20, [NSString stringWithFormat:@"a handler waits for another queue's, %s: %d of 20", kernel ? "a kernel" : "a copy", waited]); }

        /* a copy's handler that waits for what the same thread commits next: read back by the CPU, or not */
        for (int back = 0; back < 2; back++) { __block int waited = 0; int ends = 0; id<MTLCommandQueue> other = [dev newCommandQueue]; id<MTLBuffer> z = zeros(), y = zeros();
          for (int r = 0; r < 20; r++) { dispatch_semaphore_t s = dispatch_semaphore_create(0), end = dispatch_semaphore_create(0);
            id<MTLCommandBuffer> c = [queue commandBuffer]; copy(c, z, back ? out : y);
            [c addCompletedHandler:^(id<MTLCommandBuffer> d) { waited += !dispatch_semaphore_wait(s, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC)); dispatch_semaphore_signal(end); }]; [c commit];
            id<MTLCommandBuffer> e = [other commandBuffer]; copy(e, z, a);
            [e addCompletedHandler:^(id<MTLCommandBuffer> d) { dispatch_semaphore_signal(s); }]; [e commit];
            ends += !dispatch_semaphore_wait(end, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)); if (waited != r + 1) break; }
          check(waited == 20 && ends == 20, [NSString stringWithFormat:@"a copy's handler waits for the next commit%s: %d of 20", back ? ", read back" : "", waited]); }

        /* one queue's kernels and small copies, committed by several threads: a handler at a time */
        { __block _Atomic int in = 0, overlap = 0, ran = 0; enum { T = 4, K = 100 };
          dispatch_apply(T, dispatch_get_global_queue(0, 0), ^(size_t t) { id<MTLBuffer> x = zeros(), y = zeros();
            for (int k = 0; k < K; k++) @autoreleasepool { id<MTLCommandBuffer> c = [queue commandBuffer]; if ((k + t) % 3) copy(c, x, y); else encode(c, add, x, 1);
              [c addCompletedHandler:^(id<MTLCommandBuffer> d) { if (atomic_fetch_add(&in, 1)) atomic_fetch_add(&overlap, 1); usleep(20); atomic_fetch_sub(&in, 1); atomic_fetch_add(&ran, 1); }]; [c commit]; } });
          for (int i = 0; i < 1000 && ran < T * K; i++) usleep(1000);
          check(ran == T * K && !overlap, [NSString stringWithFormat:@"one queue, 4 threads: %d of 400 handlers, %d at the same time as another", ran, overlap]); }

        /* queues that the app lets go of while handlers are still to run */
        { __block _Atomic int ran = 0;
          for (int r = 0; r < 200; r++) @autoreleasepool { id<MTLCommandQueue> q = [dev newCommandQueue];
            for (int k = 0; k < 3; k++) { id<MTLCommandBuffer> c = [q commandBuffer]; encode(c, spin, a, 1000); [c addCompletedHandler:^(id<MTLCommandBuffer> d) { atomic_fetch_add(&ran, 1); }]; [c commit]; } }
          for (int i = 0; i < 5000 && ran < 600; i++) usleep(1000);
          check(ran == 600, [NSString stringWithFormat:@"200 queues let go of at once: %d of 600 handlers", ran]);
          mach_msg_type_number_t threads = 0; thread_act_array_t list; usleep(2500000); task_threads(mach_task_self(), &list, &threads);
          check(threads < 100, [NSString stringWithFormat:@"their threads end: %u are left", threads]); }

        /* many threads, each with a queue */
        { enum { T = 8, K = 60 }; __block _Atomic int ran = 0, bad = 0;
          dispatch_apply(T, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^(size_t t) { @autoreleasepool {
            id<MTLCommandQueue> q = [dev newCommandQueue]; id<MTLBuffer> p = [dev newBufferWithLength:N * 4 options:MTLResourceStorageModePrivate], r = [dev newBufferWithLength:N * 4 options:MTLResourceStorageModeShared];
            id<MTLCommandBuffer> c = [q commandBuffer]; id<MTLBlitCommandEncoder> e = [c blitCommandEncoder]; [e fillBuffer:p range:NSMakeRange(0, N * 4) value:0]; [e endEncoding]; [c commit];
            for (int i = 0; i < K; i++) @autoreleasepool { c = [q commandBuffer]; encode(c, add, p, (uint32_t)t + 1); [c addCompletedHandler:^(id<MTLCommandBuffer> d) { atomic_fetch_add(&ran, 1); }]; [c commit]; if (i % 9 == 0) [c waitUntilCompleted]; }
            c = [q commandBuffer]; copy(c, p, r); [c commit]; [c waitUntilCompleted]; if (!all(r, (uint32_t)(t + 1) * K)) atomic_fetch_add(&bad, 1); } });
          for (int i = 0; i < 1000 && ran < T * K; i++) usleep(1000);
          check(ran == T * K && !bad, [NSString stringWithFormat:@"8 threads: %d of %d handlers, %d wrong sums", ran, T * K, bad]); }
        /* buffers that the app has let go of stay until the card is done, also when only a handler is left */
        { __block int ran = 0; int wrong = 0; dispatch_semaphore_t s = dispatch_semaphore_create(0);
          for (int r = 0; r < 20; r++) { id<MTLBuffer> sum = [dev newBufferWithLength:N * 4 options:MTLResourceStorageModeShared];
            @autoreleasepool { id<MTLBuffer> b = zeros(); id<MTLCommandBuffer> c = [queue commandBuffer]; encode(c, spin, b, 20000); encode(c, add, b, 1);
              [c addCompletedHandler:^(id<MTLCommandBuffer> d) { ran++; dispatch_semaphore_signal(s); }]; [c commit];
              id<MTLCommandBuffer> e = [queue commandBuffer]; copy(e, b, sum); [e addCompletedHandler:^(id<MTLCommandBuffer> d) { ran++; }]; [e commit]; }
            @autoreleasepool { for (int k = 0; k < 4; k++) { id<MTLBuffer> x = [dev newBufferWithLength:N * 4 options:MTLResourceStorageModePrivate]; id<MTLCommandBuffer> c = [queue commandBuffer]; id<MTLBlitCommandEncoder> e = [c blitCommandEncoder]; [e fillBuffer:x range:NSMakeRange(0, N * 4) value:0xee]; [e endEncoding]; [c commit]; } }
            dispatch_semaphore_wait(s, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC));
            id<MTLCommandBuffer> c = [queue commandBuffer]; [c addCompletedHandler:^(id<MTLCommandBuffer> d) { }]; [c commit]; [c waitUntilCompleted];
            uint32_t x = 0; for (int k = 0; k < 20000; k++) x = x * 1664525 + 1013904223; wrong += !all(sum, x + 1); }
          check(ran == 40 && !wrong, [NSString stringWithFormat:@"buffers that the app let go of: %d of 40 handlers, %d wrong", ran, wrong]); }

        /* llama.cpp's uploads: a small copy by itself, and a semaphore that its handler signals */
        { __block int ran = 0; int wrong = 0; double times[200]; dispatch_semaphore_t s = dispatch_semaphore_create(0);
          id<MTLBuffer> from = [dev newBufferWithLength:N * 4 options:MTLResourceStorageModeShared], to = [dev newBufferWithLength:N * 4 options:MTLResourceStorageModePrivate];
          for (int r = 0; r < 200; r++) { for (int i = 0; i < N; i++) ((uint32_t *)from.contents)[i] = (uint32_t)r + 7;
            id<MTLCommandBuffer> c = [queue commandBuffer]; copy(c, from, to); [c addCompletedHandler:^(id<MTLCommandBuffer> d) { ran++; dispatch_semaphore_signal(s); }];
            const double t0 = now(); [c commit]; dispatch_semaphore_wait(s, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)); times[r] = now() - t0;
            c = [queue commandBuffer]; copy(c, to, out); [c commit]; [c waitUntilCompleted]; wrong += !all(out, (uint32_t)r + 7); }
          qsort_b(times, 200, sizeof *times, ^(const void *x, const void *y) { return *(const double *)x < *(const double *)y ? -1 : 1; });
          check(ran == 200 && !wrong, [NSString stringWithFormat:@"200 small uploads, %d handlers, %d wrong, median %.3f ms from commit to handler", ran, wrong, times[100] * 1e3]); }

        /* errors reach the handler */
        { __block int state = 0; a = zeros(); for (int i = 0; i < 3; i++) { id<MTLCommandBuffer> b = [queue commandBuffer]; encode(b, spin, a, 200000); [b addCompletedHandler:^(id<MTLCommandBuffer> d) { state = state * 10 + 1; }]; [b commit]; }
          id<MTLCommandBuffer> c = [queue commandBuffer]; id<MTLComputeCommandEncoder> e = [c computeCommandEncoder];
          [e dispatchThreads:MTLSizeMake(N, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)]; [e endEncoding]; /* no pipeline */
          [c addCompletedHandler:^(id<MTLCommandBuffer> d) { state = state * 10 + (d.status == MTLCommandBufferStatusError && d.error ? 2 : 3); }]; [c commit]; [c waitUntilCompleted];
          check(state == 1112, [NSString stringWithFormat:@"a command buffer that can't run: its handler is called with the error, after the others' (%d)", state]); }
        if (argc > 2 && !strcmp(argv[2], "stop")) { __block int state = 0;
          id<MTLCommandBuffer> c = [queue commandBuffer]; id<MTLComputeCommandEncoder> e = [c computeCommandEncoder]; /* no buffer 1 */
          [e setComputePipelineState:add]; [e setBuffer:a offset:0 atIndex:0]; [e dispatchThreads:MTLSizeMake(N, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)]; [e endEncoding];
          [c addCompletedHandler:^(id<MTLCommandBuffer> d) { state = d.status == MTLCommandBufferStatusError && d.error ? 2 : 3; }]; double t0 = now(); [c commit]; [c waitUntilCompleted];
          check(state == 2 && c.status == MTLCommandBufferStatusError, [NSString stringWithFormat:@"the card stops: the handler gets the error, after %.1f s", now() - t0]); }
        printf("%d failed\n", failed);
    }
    return failed != 0;
}
