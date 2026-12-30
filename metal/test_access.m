// SPDX-License-Identifier: MIT
// Vectors in buffers bound at any multiple of 4 bytes, and loops that threads leave at different times: each kernel's
// result against the same worked out here. For Nvidia cards, which stop at a vector that isn't aligned to its size.
// clang -O2 -fobjc-arc -framework Metal -framework Foundation -framework CoreGraphics test_access.m -o test_access
// test_access [part of the device's name, default NVIDIA]
#import <Metal/Metal.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static NSString *const source =
    @"#include <metal_stdlib>\nusing namespace metal;\n"
     "struct Node { packed_float3 lo; uint first; packed_float3 hi; uint count; float4 box; };\n"
     /* whole vectors, at an index */
     "kernel void vec4(device const float4 *a [[buffer(0)]], device float4 *b [[buffer(1)]], uint i [[thread_position_in_grid]])"
     " { b[i] = a[i ^ 1].wzyx + 1; }\n"
     "kernel void vec3(device const float3 *a [[buffer(0)]], device float3 *b [[buffer(1)]], uint i [[thread_position_in_grid]])"
     " { b[i] = a[i ^ 1].zyx + 1; }\n"
     "kernel void bytes4(device const uchar4 *a [[buffer(0)]], device uchar4 *b [[buffer(1)]], uint i [[thread_position_in_grid]])"
     " { b[i] = a[i ^ 1].wzyx ^ uchar4(1, 2, 3, 4); }\n"
     "kernel void half4s(device const ushort4 *a [[buffer(0)]], device ushort4 *b [[buffer(1)]], uint i [[thread_position_in_grid]])"
     " { b[i] = a[i ^ 1].wzyx ^ ushort4(1, 2, 3, 4); }\n"
     /* a structure's members */
     "kernel void nodes(device const Node *a [[buffer(0)]], device Node *b [[buffer(1)]], uint i [[thread_position_in_grid]])"
     " { Node n = a[i ^ 1]; n.first += n.count; n.lo = n.hi; n.box = n.box.wzyx; b[i] = n; }\n"
     /* float4 at any multiple of 4 bytes, as llama.cpp and MPS do: behind the shader's promise */
     "kernel void cast(device const float *a [[buffer(0)]], device float4 *b [[buffer(1)]], constant uint &k [[buffer(2)]],"
     " uint i [[thread_position_in_grid]]) { b[i] = *(device const float4 *)(a + i * k + 1); }\n"
     /* loops: a break in the middle, a continue, and one loop in another that is left early */
     "kernel void loops(device const uint *a [[buffer(0)]], device uint *b [[buffer(1)]], uint i [[thread_position_in_grid]]) {"
     " uint x = a[i] & 1023, s = 0;"
     " for (uint n = 0;; n++) { s += a[(i + n) & 4095] & 255; if (s > x) break; s ^= n; if (n > 90) break; s += 3; }"
     " for (uint n = 0; n < (x & 31); n++) { if ((a[(i * 3 + n) & 4095] & 3) == 1) continue; s = s * 5 + n; }"
     " for (uint n = 0; n < (x & 7); n++) { uint t = 0;"
     "  while (true) { t += 1 + (a[(i + t) & 4095] & 7); if (t > 40) break; if ((t & 15) == 9) { s += t; break; } if (t == 21) { s ^= 77; continue; } s += 1; }"
     "  if (s % 11 == 0) break; s = s * 3 + t; }"
     " b[i] = s; }\n"
     /* what the threads of a SIMD-group do after a loop that they left at different times, they do together */
     "kernel void together(device const uint *a [[buffer(0)]], device uint *b [[buffer(1)]], uint i [[thread_position_in_grid]]) {"
     " uint s = 0; for (uint n = 0; n < 64; n++) { s += n; if (n == (a[i] & 63)) break; }"
     " b[i] = simd_sum(1u) * 65536 + (simd_sum(s) & 65535); }\n";

enum { N = 4096, BYTES = N * 64 + 256 };
static uint32_t in[BYTES / 4], want[BYTES / 4];
static int failed;

static void loops(const uint32_t *a, uint32_t *b, uint32_t i) {
    uint32_t x = a[i] & 1023, s = 0;
    for (uint32_t n = 0;; n++) { s += a[(i + n) & 4095] & 255; if (s > x) break; s ^= n; if (n > 90) break; s += 3; }
    for (uint32_t n = 0; n < (x & 31); n++) { if ((a[(i * 3 + n) & 4095] & 3) == 1) continue; s = s * 5 + n; }
    for (uint32_t n = 0; n < (x & 7); n++) {
        uint32_t t = 0;
        while (1) {
            t += 1 + (a[(i + t) & 4095] & 7);
            if (t > 40) break;
            if ((t & 15) == 9) { s += t; break; }
            if (t == 21) { s ^= 77; continue; }
            s += 1;
        }
        if (s % 11 == 0) break;
        s = s * 3 + t;
    }
    b[i] = s;
}
static uint32_t plus1(uint32_t w) { /* a float's bits */
    float f;
    memcpy(&f, &w, 4);
    f += 1;
    memcpy(&w, &f, 4);
    return w;
}
/* a, b: where the buffers are bound; k: cast's stride */
static void expect(int kind, const uint8_t *a8, uint8_t *b8, uint32_t k) {
    const uint32_t *a = (const uint32_t *)a8;
    uint32_t *b = (uint32_t *)b8;
    for (uint32_t i = 0; i < N; i++) {
        const uint32_t j = i ^ 1;
        switch (kind) {
        case 0: for (int c = 0; c < 4; c++) b[4 * i + c] = plus1(a[4 * j + 3 - c]); break;
        case 1: for (int c = 0; c < 3; c++) b[4 * i + c] = plus1(a[4 * j + 2 - c]); break;
        case 2: for (int c = 0; c < 4; c++) b8[4 * i + c] = a8[4 * j + 3 - c] ^ (c + 1); break;
        case 3: for (int c = 0; c < 4; c++) ((uint16_t *)b8)[4 * i + c] = ((const uint16_t *)a8)[4 * j + 3 - c] ^ (c + 1); break;
        case 4: {
            uint32_t n[12];
            memcpy(n, a + 12 * j, 48);
            n[3] += n[7];
            memcpy(n, n + 4, 12);
            for (int c = 0; c < 4; c++) b[12 * i + 8 + c] = n[11 - c];
            memcpy(b + 12 * i, n, 32);
            break;
        }
        case 5: memcpy(b + 4 * i, a + i * k + 1, 16); break;
        case 6: loops(a, b, i); break;
        case 7: {
            uint32_t s = 0;
            for (uint32_t t = i & ~31u; t < (i | 31) + 1; t++) for (uint32_t n = 0; n <= (a[t] & 63); n++) s += n;
            b[i] = 32 * 65536 + (s & 65535);
            break;
        }
        }
    }
}

int main(int argc, char **argv) {
    @autoreleasepool {
        id<MTLDevice> d = nil;
        for (id<MTLDevice> x in MTLCopyAllDevices())
            if (strstr(x.name.UTF8String, argc > 1 ? argv[1] : "NVIDIA")) d = x;
        if (!d) return puts("FAIL no such device"), 1;
        printf("device: %s\n", d.name.UTF8String);
        NSError *e = nil;
        id<MTLLibrary> l = [d newLibraryWithSource:source options:nil error:&e];
        if (!l) return printf("FAIL %s\n", e.description.UTF8String), 1;
        id<MTLCommandQueue> q = [d newCommandQueue];
        static const char *const names[] = {"vec4", "vec3", "bytes4", "half4s", "nodes", "cast", "loops", "together"};
        for (uint32_t i = 0; i < BYTES / 4; i++) { /* floats of up to 1000, so that adding 1 matters */
            const float f = (float)arc4random_uniform(1000000) / 1000;
            memcpy(in + i, &f, 4);
        }
        for (int kind = 0; kind < 8; kind++) {
            id<MTLComputePipelineState> p = [d newComputePipelineStateWithFunction:[l newFunctionWithName:@(names[kind])] error:&e];
            if (!p) { printf("FAIL %s: %s\n", names[kind], e.description.UTF8String); failed++; continue; }
            int wrong = 0, runs = 0;
            for (int from = 0; from < 36; from += 4) for (int to = 0; to < 36; to += 12) for (uint32_t k = 1; k < (kind == 5 ? 6 : 2); k++) @autoreleasepool {
                id<MTLBuffer> a = [d newBufferWithBytes:in length:BYTES options:0], b = [d newBufferWithLength:BYTES options:0];
                memset(b.contents, 0x5a, BYTES);
                memset(want, 0x5a, BYTES);
                id<MTLCommandBuffer> c = [q commandBuffer];
                id<MTLComputeCommandEncoder> en = [c computeCommandEncoder];
                [en setComputePipelineState:p];
                [en setBuffer:a offset:from atIndex:0];
                [en setBuffer:b offset:to atIndex:1];
                [en setBytes:&k length:4 atIndex:2];
                const NSUInteger w[3] = {64, 32, 128};
                [en dispatchThreads:MTLSizeMake(N, 1, 1) threadsPerThreadgroup:MTLSizeMake(w[runs % 3], 1, 1)];
                [en endEncoding];
                [c commit];
                [c waitUntilCompleted];
                expect(kind, (const uint8_t *)in + from, (uint8_t *)want + to, k);
                if (kind == 1) /* a float3's fourth word may be written or not */
                    for (uint32_t i = 0; i < N; i++) want[to / 4 + 4 * i + 3] = ((uint32_t *)b.contents)[to / 4 + 4 * i + 3];
                wrong += memcmp(b.contents, want, BYTES) != 0;
                runs++;
            }
            printf("%s %s: %d of %d wrong\n", wrong ? "FAIL" : "PASS", names[kind], wrong, runs);
            failed += !!wrong;
        }
        return !!failed;
    }
}
