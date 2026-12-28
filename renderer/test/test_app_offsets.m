// SPDX-License-Identifier: MIT
// Kernels over buffers bound at any offset that Metal allows, not only the ones that suit the card.
// clang -O2 -fobjc-arc -framework Metal -framework Foundation test_app_offsets.m -o test_app_offsets
#import <Metal/Metal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SIZE = 300000, ROUNDS = 200 };
static NSString *const source =
    @"#include <metal_stdlib>\nusing namespace metal;\n"
     "kernel void copy(const device uchar *from [[buffer(0)]], device uchar *to [[buffer(1)]], constant uint &n [[buffer(2)]]) {"
     " for (uint i = 0; i < n; i++) to[i] = from[i]; }"
     "kernel void both(device uint *a [[buffer(0)]], device uint *b [[buffer(1)]], uint i [[thread_position_in_grid]]) {"
     " a[i] = i * 3 + 1; b[i] = i * 5 + 2; }"
     "kernel void wide(const device float4 *from [[buffer(0)]], device packed_float4 *to [[buffer(1)]], uint i [[thread_position_in_grid]]) {"
     " to[i] = from[i] * 2; }";
static id<MTLDevice> d;
static id<MTLCommandQueue> q;
static id<MTLLibrary> l;
static int failed;
static void say(int wrong, int of, const char *what) {
    failed += !!wrong;
    printf("%s %s: %d of %d wrong\n", wrong ? "FAIL" : "PASS", what, wrong, of);
}
static id<MTLComputePipelineState> kernel(NSString *name) {
    NSError *e = nil;
    id<MTLComputePipelineState> p = [d newComputePipelineStateWithFunction:[l newFunctionWithName:name] error:&e];
    if (!p) printf("FAIL %s\n", e.description.UTF8String), exit(1);
    return p;
}
/* one thread copies n bytes, and a blit in the same command buffer reads the whole of what it wrote to */
static void copies(int step, const char *what) {
    id<MTLComputePipelineState> p = kernel(@"copy");
    id<MTLBuffer> from = [d newBufferWithLength:SIZE options:0], back = [d newBufferWithLength:SIZE options:0];
    id<MTLBuffer> to = [d newBufferWithLength:SIZE options:MTLResourceStorageModePrivate];
    static uint8_t want[SIZE];
    int wrong = 0;
    memset(want, 0, SIZE);
    arc4random_buf(from.contents, SIZE);
    for (int i = 0; i < ROUNDS; i++) @autoreleasepool {
        id<MTLCommandBuffer> c = [q commandBuffer];
        if (!i) {
            id<MTLBlitCommandEncoder> zero = [c blitCommandEncoder];
            [zero fillBuffer:to range:NSMakeRange(0, SIZE) value:0];
            [zero endEncoding];
        }
        id<MTLComputeCommandEncoder> en = [c computeCommandEncoder];
        [en setComputePipelineState:p];
        for (int k = 0; k < 3; k++) {
            const uint32_t n = 1 + arc4random_uniform(6000);
            const uint32_t at = step * arc4random_uniform((SIZE - 6000) / step), into = step * arc4random_uniform((SIZE - 6000) / step);
            [en setBuffer:from offset:at atIndex:0];
            [en setBuffer:to offset:into atIndex:1];
            [en setBytes:&n length:4 atIndex:2];
            [en dispatchThreadgroups:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
            memcpy(want + into, (uint8_t *)from.contents + at, n);
        }
        [en endEncoding];
        id<MTLBlitCommandEncoder> out = [c blitCommandEncoder];
        [out copyFromBuffer:to sourceOffset:0 toBuffer:back destinationOffset:0 size:SIZE];
        [out endEncoding];
        [c commit];
        [c waitUntilCompleted];
        wrong += !!memcmp(back.contents, want, SIZE);
    }
    say(wrong, ROUNDS, what);
}
/* two arguments that are parts of one buffer, both written */
static void parts(void) {
    id<MTLComputePipelineState> p = kernel(@"both");
    id<MTLBuffer> b = [d newBufferWithLength:SIZE options:0];
    int wrong = 0;
    for (int i = 0; i < ROUNDS; i++) @autoreleasepool {
        const uint32_t n = 1 + arc4random_uniform(2000), one = 4 * arc4random_uniform(8), two = 100000 + 4 * arc4random_uniform(8);
        memset(b.contents, 0xee, SIZE);
        id<MTLCommandBuffer> c = [q commandBuffer];
        id<MTLComputeCommandEncoder> en = [c computeCommandEncoder];
        [en setComputePipelineState:p];
        [en setBuffer:b offset:one atIndex:0];
        [en setBuffer:b offset:two atIndex:1];
        [en dispatchThreads:MTLSizeMake(n, 1, 1) threadsPerThreadgroup:MTLSizeMake(32, 1, 1)];
        [en endEncoding];
        [c commit];
        [c waitUntilCompleted];
        const uint32_t *x = (uint32_t *)((char *)b.contents + one), *y = (uint32_t *)((char *)b.contents + two);
        int bad = x[n] != 0xeeeeeeee || y[n] != 0xeeeeeeee;
        for (uint32_t k = 0; k < n; k++) bad |= x[k] != k * 3 + 1 || y[k] != k * 5 + 2;
        wrong += bad;
    }
    say(wrong, ROUNDS, "two parts of one buffer, both written");
}
/* vectors: the source at 16 bytes, as Metal asks of a float4, the packed ones at 4 */
static void vectors(void) {
    id<MTLComputePipelineState> p = kernel(@"wide");
    id<MTLBuffer> from = [d newBufferWithLength:SIZE options:0], to = [d newBufferWithLength:SIZE options:0];
    float *f = from.contents;
    int wrong = 0;
    for (int i = 0; i < SIZE / 4; i++) f[i] = (float)i;
    for (int i = 0; i < ROUNDS; i++) @autoreleasepool {
        const uint32_t n = 1 + arc4random_uniform(2000), at = 16 * arc4random_uniform(1000), into = 4 * arc4random_uniform(4000);
        id<MTLCommandBuffer> c = [q commandBuffer];
        id<MTLComputeCommandEncoder> en = [c computeCommandEncoder];
        [en setComputePipelineState:p];
        [en setBuffer:from offset:at atIndex:0];
        [en setBuffer:to offset:into atIndex:1];
        [en dispatchThreads:MTLSizeMake(n, 1, 1) threadsPerThreadgroup:MTLSizeMake(32, 1, 1)];
        [en endEncoding];
        [c commit];
        [c waitUntilCompleted];
        const float *x = f + at / 4, *y = (float *)to.contents + into / 4;
        int bad = 0;
        for (uint32_t k = 0; k < 4 * n; k++) bad |= y[k] != x[k] * 2;
        wrong += bad;
    }
    say(wrong, ROUNDS, "packed vectors at 4 bytes");
}
int main(void) {
    @autoreleasepool {
        NSError *e = nil;
        d = MTLCreateSystemDefaultDevice();
        q = [d newCommandQueue];
        l = [d newLibraryWithSource:source options:nil error:&e];
        printf("device: %s\n", d.name.UTF8String);
        if (!l) return printf("FAIL %s\n", e.description.UTF8String), 1;
        copies(16, "copies at multiples of 16 bytes");
        copies(4, "copies at multiples of 4 bytes");
        copies(1, "copies at any byte");
        parts();
        vectors();
        return !!failed;
    }
}
