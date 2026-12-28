// SPDX-License-Identifier: MIT
// Constant buffers: read right at any offset they are bound at, past 64 KiB, by many threads that take different ways, with
// many of them bound or one missing, and with what the card, the CPU or setBytes: wrote last.
// clang -O2 -fobjc-arc -framework Metal -framework Foundation -framework CoreGraphics test_constants.m -o test_constants
// test_constants [part of the device's name, default NVIDIA]
#import <Metal/Metal.h>
#include <stdio.h>
#include <string.h>

static NSString *const source =
    @"#include <metal_stdlib>\nusing namespace metal;\n"
     "struct P { uint a; float b; packed_float3 c; uchar d[4]; ushort e, f; uint n; float4x4 m; ulong g; uint tail[8]; };\n"
     "kernel void members(constant P &p [[buffer(0)]], device float *o [[buffer(1)]], uint i [[thread_position_in_grid]]) {"
     " float s = 0; for (uint k = 0; k < p.n + (i & 7); k++) { if ((i >> (k & 7)) & 1) s += p.b * k; else if (k % 3 == i % 3) s -= p.m[k & 3][i & 3]; else s += p.tail[k & 7]; }"
     " o[i] = s + p.a + p.c.x + p.c.y * 2 + p.c.z * 4 + p.d[0] + p.d[3] * 2 + p.e + p.f * 2 + float(p.g >> 32) + float(uint(p.g)) + p.m[2][1]; }\n"
     "struct Big { uint head; uint pad[16383]; uint far; uint more[4]; };\n"
     "kernel void far(constant Big &p [[buffer(0)]], device uint *o [[buffer(1)]], uint i [[thread_position_in_grid]]) {"
     " o[i] = p.head + p.pad[16382] * 3 + p.far * 5 + p.more[3] * 7 + p.pad[i & 1023]; }\n"
     "kernel void put(constant uint4 &p [[buffer(0)]], device uint4 *o [[buffer(1)]], uint i [[thread_position_in_grid]]) { o[i] = p + i; }\n"
     "kernel void sum(constant uint4 &p [[buffer(0)]], device atomic_uint *o [[buffer(1)]], uint i [[thread_position_in_grid]]) {"
     " uint4 v = p; if (i & 1) v = v.wzyx; atomic_fetch_add_explicit(o, v.x + v.y * 3 + v.z * 5 + v.w * 7, memory_order_relaxed); }\n"
     "kernel void many(device uint *o [[buffer(0)]], constant uint2 &b1 [[buffer(1)]], constant uint2 &b2 [[buffer(2)]], constant uint2 &b3 [[buffer(3)]],"
     " constant uint2 &b4 [[buffer(4)]], constant uint2 &b5 [[buffer(5)]], constant uint2 &b6 [[buffer(6)]], constant uint2 &b7 [[buffer(7)]], constant uint2 &b8 [[buffer(8)]],"
     " constant uint2 &b9 [[buffer(9)]], constant uint2 &b10 [[buffer(10)]], constant uint2 &b11 [[buffer(11)]], constant uint2 &b12 [[buffer(12)]], constant uint2 &b13 [[buffer(13)]],"
     " constant uint2 &b14 [[buffer(14)]], constant uint2 &b15 [[buffer(15)]], constant uint2 &b16 [[buffer(16)]], uint i [[thread_position_in_grid]]) {"
     " uint s = 0; for (uint k = 0; k < (i & 31); k++) { switch ((i + k) & 15) { case 0: s += b1.x; break; case 1: s += b2.y; break; case 2: s += b3.x; break; case 3: s += b4.y; break;"
     " case 4: s += b5.x; break; case 5: s += b6.y; break; case 6: s += b7.x; break; case 7: s += b8.y; break; case 8: s += b9.x; break; case 9: s += b10.y; break; case 10: s += b11.x; break;"
     " case 11: s += b12.y; break; case 12: s += b13.x; break; case 13: s += b14.y; break; case 14: s += b15.x; break; default: s += b16.y; } s = s * 3 + 1; } o[i] = s; }\n"
     "kernel void maybe(device uint *o [[buffer(0)]], constant uint &have [[buffer(1)]], constant uint4 *p [[buffer(2)]], uint i [[thread_position_in_grid]]) {"
     " uint s = i; for (uint k = 0; k < 5; k++) if (have + (i & k) > 1000) s += (*p)[k & 3]; o[i] = s; }\n";
struct P { uint32_t a; float b, c[3]; uint8_t d[4]; uint16_t e, f; uint32_t n; float m[4][4]; uint64_t g; uint32_t tail[8]; };
enum { N = 4096 };
static int failed;
static void check(int bad, NSString *what) { printf("%s  %s: %d wrong\n", bad ? "FAIL" : "PASS", what.UTF8String, bad); fflush(stdout); failed += bad != 0; }

int main(int argc, char **argv) {
    @autoreleasepool {
        const char *name = argc > 1 ? argv[1] : "NVIDIA";
        id<MTLDevice> dev = nil;
        for (id<MTLDevice> d in MTLCopyAllDevices()) if (strstr(d.name.UTF8String, name)) dev = d;
        if (!dev) { printf("no device\n"); return 2; }
        printf("%s\n", dev.name.UTF8String);
        NSError *err = nil;
        id<MTLLibrary> lib = [dev newLibraryWithSource:source options:nil error:&err];
        if (!lib) { printf("%s\n", err.description.UTF8String); return 2; }
        NSMutableDictionary<NSString *, id<MTLComputePipelineState>> *pso = [NSMutableDictionary dictionary];
        for (NSString *k in lib.functionNames) if (!(pso[k] = [dev newComputePipelineStateWithFunction:[lib newFunctionWithName:k] error:&err])) { printf("%s\n", err.description.UTF8String); return 2; }
        id<MTLCommandQueue> q = [dev newCommandQueue];
        id<MTLBuffer> out = [dev newBufferWithLength:N * 16 options:MTLResourceStorageModeShared];
        id<MTLCommandBuffer> (^run)(NSString *, void (^)(id<MTLComputeCommandEncoder>)) = ^(NSString *k, void (^set)(id<MTLComputeCommandEncoder>)) {
            id<MTLCommandBuffer> c = [q commandBuffer]; id<MTLComputeCommandEncoder> e = [c computeCommandEncoder];
            [e setComputePipelineState:pso[k]]; set(e); [e dispatchThreads:MTLSizeMake(N, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)]; [e endEncoding];
            [c commit]; [c waitUntilCompleted]; return c; };

        /* a structure's members, by loops that threads leave at different times, at several offsets */
        for (int storage = 0; storage < 2; storage++) for (NSNumber *off in @[@0, @64, @16, @32, @256, @4096, @80]) {
            const NSUInteger at = off.unsignedIntegerValue; int bad = 0;
            id<MTLBuffer> b = [dev newBufferWithLength:at + 256 options:storage ? MTLResourceStorageModeManaged : MTLResourceStorageModeShared];
            for (int r = 0; r < 3; r++) {
                struct P p = {.a = 11 + r, .b = 0.5f + r, .c = {1, 2 + r, 3}, .d = {4, 5, 6, 7 + r}, .e = 100 + r, .f = 200, .n = 9 + r, .g = 5ull << 32 | (40 + r)};
                for (int i = 0; i < 16; i++) p.m[i / 4][i % 4] = i * 0.25f + r;
                for (int i = 0; i < 8; i++) p.tail[i] = i * i + r;
                memcpy((char *)b.contents + at, &p, sizeof p); if (storage) [b didModifyRange:NSMakeRange(at, sizeof p)];
                run(@"members", ^(id<MTLComputeCommandEncoder> e) { [e setBuffer:b offset:at atIndex:0]; [e setBuffer:out offset:0 atIndex:1]; });
                const float *o = out.contents;
                for (uint32_t i = 0; i < N; i++) { float s = 0;
                    for (uint32_t k = 0; k < p.n + (i & 7); k++) { if ((i >> (k & 7)) & 1) s += p.b * k; else if (k % 3 == i % 3) s -= p.m[k & 3][i & 3]; else s += p.tail[k & 7]; }
                    s = s + p.a + p.c[0] + p.c[1] * 2 + p.c[2] * 4 + p.d[0] + p.d[3] * 2 + p.e + p.f * 2 + (float)(p.g >> 32) + (float)(uint32_t)p.g + p.m[2][1];
                    bad += o[i] != s; } }
            check(bad, [NSString stringWithFormat:@"members, a %s buffer bound at %lu", storage ? "managed" : "shared", (unsigned long)at]); }

        /* past 64 KiB */
        for (NSNumber *off in @[@0, @64, @16]) { const NSUInteger at = off.unsignedIntegerValue, len = 65536 + 20; int bad = 0;
            id<MTLBuffer> b = [dev newBufferWithLength:at + len options:MTLResourceStorageModeShared]; uint32_t *p = (uint32_t *)((char *)b.contents + at);
            for (uint32_t i = 0; i < len / 4; i++) p[i] = i * 2654435761u;
            run(@"far", ^(id<MTLComputeCommandEncoder> e) { [e setBuffer:b offset:at atIndex:0]; [e setBuffer:out offset:0 atIndex:1]; });
            for (uint32_t i = 0; i < N; i++) bad += ((uint32_t *)out.contents)[i] != p[0] + p[16383] * 3 + p[16384] * 5 + p[16388] * 7 + p[1 + (i & 1023)];
            check(bad, [NSString stringWithFormat:@"64 KiB and more, bound at %lu", (unsigned long)at]); }

        /* what the card wrote just before, in one encoder, in several, and in several command buffers */
        for (int way = 0; way < 4; way++) { id<MTLBuffer> v = [dev newBufferWithLength:N * 16 options:MTLResourceStorageModePrivate], total = [dev newBufferWithLength:4 options:MTLResourceStorageModeShared]; int bad = 0;
            for (int r = 0; r < 40; r++) { *(uint32_t *)total.contents = 0; uint32_t want = 0; id<MTLCommandBuffer> c = [q commandBuffer];
                id<MTLComputeCommandEncoder> e = way == 3 ? [c computeCommandEncoderWithDispatchType:MTLDispatchTypeConcurrent] : [c computeCommandEncoder];
                for (uint32_t k = 0; k < 12; k++) { uint32_t s[4] = {r * 1000 + k, k * 7, r, 5}, w[4]; const uint32_t place = (k * 37) % N;
                    [e setComputePipelineState:pso[@"put"]]; [e setBytes:s length:16 atIndex:0]; [e setBuffer:v offset:0 atIndex:1]; [e dispatchThreads:MTLSizeMake(N, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
                    if (way == 1) { [e endEncoding]; e = [c computeCommandEncoder]; }
                    if (way == 2) { [e endEncoding]; [c commit]; c = [q commandBuffer]; e = [c computeCommandEncoder]; }
                    if (way == 3) [e memoryBarrierWithScope:MTLBarrierScopeBuffers];
                    [e setComputePipelineState:pso[@"sum"]]; [e setBuffer:v offset:place * 16 atIndex:0]; [e setBuffer:total offset:0 atIndex:1]; [e dispatchThreads:MTLSizeMake(256, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
                    if (way == 3) [e memoryBarrierWithScope:MTLBarrierScopeBuffers];
                    for (int i = 0; i < 4; i++) w[i] = s[i] + place;
                    want += 128 * (w[0] + w[1] * 3 + w[2] * 5 + w[3] * 7) + 128 * (w[3] + w[2] * 3 + w[1] * 5 + w[0] * 7); }
                [e endEncoding]; [c commit]; [c waitUntilCompleted]; bad += *(uint32_t *)total.contents != want; }
            check(bad, @[@"written by the card just before, one encoder", @"written just before, an encoder each", @"written just before, a command buffer each", @"written just before, barriers"][way]); }

        /* the CPU changes it between command buffers; setBytes: a new value each time */
        { id<MTLBuffer> b = [dev newBufferWithLength:64 options:MTLResourceStorageModeShared]; int bad = 0, badBytes = 0;
          for (uint32_t r = 0; r < 200; r++) { uint32_t s[4] = {r, r * 3, r ^ 77, 9}; memcpy(b.contents, s, 16);
            run(@"put", ^(id<MTLComputeCommandEncoder> e) { [e setBuffer:b offset:0 atIndex:0]; [e setBuffer:out offset:0 atIndex:1]; });
            for (uint32_t i = 0; i < N; i += 61) for (int k = 0; k < 4; k++) bad += ((uint32_t *)out.contents)[i * 4 + k] != s[k] + i;
            s[0] += 1000000; const uint32_t *t = s;
            run(@"put", ^(id<MTLComputeCommandEncoder> e) { [e setBytes:t length:16 atIndex:0]; [e setBuffer:out offset:0 atIndex:1]; });
            for (uint32_t i = 0; i < N; i += 61) for (int k = 0; k < 4; k++) badBytes += ((uint32_t *)out.contents)[i * 4 + k] != s[k] + i; }
          check(bad, @"changed by the CPU, 200 times"); check(badBytes, @"setBytes, 200 times"); }

        /* sixteen of them */
        { id<MTLBuffer> b = [dev newBufferWithLength:16 * 256 options:MTLResourceStorageModeShared]; int bad = 0;
          for (uint32_t i = 0; i < 16; i++) { uint32_t *p = (uint32_t *)((char *)b.contents + i * 256); p[0] = i * 17 + 1; p[1] = i * 29 + 5; }
          run(@"many", ^(id<MTLComputeCommandEncoder> e) { [e setBuffer:out offset:0 atIndex:0]; for (uint32_t i = 0; i < 16; i++) [e setBuffer:b offset:i * 256 atIndex:i + 1]; });
          for (uint32_t i = 0; i < N; i++) { uint32_t s = 0; for (uint32_t k = 0; k < (i & 31); k++) { uint32_t w = (i + k) & 15; s += w & 1 ? w * 29 + 5 : w * 17 + 1; s = s * 3 + 1; } bad += ((uint32_t *)out.contents)[i] != s; }
          check(bad, @"sixteen constant buffers"); }

        /* one that isn't bound and that no thread reads */
        { int bad = 0; const uint32_t none = 0; run(@"maybe", ^(id<MTLComputeCommandEncoder> e) { [e setBuffer:out offset:0 atIndex:0]; [e setBytes:&none length:4 atIndex:1]; });
          for (uint32_t i = 0; i < N; i++) bad += ((uint32_t *)out.contents)[i] != i;
          check(bad, @"a buffer that isn't bound, never read"); }
        printf("%d failed\n", failed);
    }
    return failed != 0;
}
