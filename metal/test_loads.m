/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Loads that a condition guards, loops that load, and vectors in buffers whose strides only the arguments tell: the
 * compiler for Nvidia cards rewrites all three. Every result is compared with the same sums on the CPU.
 * clang -fobjc-arc -o /tmp/test_loads metal/test_loads.m -framework Foundation -framework Metal && /tmp/test_loads
 */
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

static const char *kSource =
    "#include <metal_stdlib>\nusing namespace metal;\n"
    "struct A { int n, w, h, r; };\n"
    /* a loop with a run-time number of rounds, and what it leaves behind */
    "kernel void sum(device const float *in [[buffer(0)]], device float *out [[buffer(1)]], constant A &a [[buffer(2)]], uint i [[thread_position_in_grid]]) {\n"
    "  float s = 0, last = -1; int k = 0, n = int(i % 19) - 1; for (; k < n; k++) { last = in[(i * 7 + k) % a.n]; s += last * float(k + 1); }\n"
    "  out[i * 4] = s; out[i * 4 + 1] = last; out[i * 4 + 2] = k; out[i * 4 + 3] = n; }\n"
    /* do-while that counts down, two loads a round, one address from the other's value */
    "kernel void indirect(device const float *in [[buffer(0)]], device float *out [[buffer(1)]], constant A &a [[buffer(2)]], device const uint *ix [[buffer(3)]], uint i [[thread_position_in_grid]]) {\n"
    "  float s = 1; uint k = i % 23; do { s = s * 0.5f + in[ix[(i + k) % a.n]]; } while (k-- != 0); out[i] = s; }\n"
    /* the number of rounds depends on what is read */
    "kernel void chase(device const float *in [[buffer(0)]], device float *out [[buffer(1)]], constant A &a [[buffer(2)]], device const uint *ix [[buffer(3)]], uint i [[thread_position_in_grid]]) {\n"
    "  uint p = i % a.n, k = 0; while (ix[p] % 5 != 0 && k < 40) { p = ix[p]; k++; } out[i] = float(p) + in[p] + float(k) * 1000; }\n"
    /* a blur with its edges guarded, both ways round, and one that has something else than zero there */
    "kernel void guarded(device const float *in [[buffer(0)]], device float *out [[buffer(1)]], constant A &a [[buffer(2)]], uint2 p [[thread_position_in_grid]]) {\n"
    "  float s = 0; for (int y = -a.r; y <= a.r; y++) for (int x = -a.r; x <= a.r; x++) { int px = int(p.x) + x, py = int(p.y) + y; float v = 0;\n"
    "    if (px >= 0 && py >= 0 && px < a.w && py < a.h) v = in[py * a.w + px]; float u = px < 0 || px >= a.w ? 3.0f : in[int(p.y) * a.w + px]; s = s * 0.75f + v + 2 * u; } out[p.y * a.w + p.x] = s; }\n"
    /* vectors, strides in the arguments */
    "kernel void strided(device const char *in [[buffer(0)]], device float *out [[buffer(1)]], constant A &a [[buffer(2)]], uint i [[thread_position_in_grid]]) {\n"
    "  float4 s = 0; for (int k = 0; k < 6; k++) s = s * 0.5f + float4(*(device const packed_float4 *)(in + (i * a.w + k * a.h + a.r))); out[i * 4] = s.x; out[i * 4 + 1] = s.y; out[i * 4 + 2] = s.z; out[i * 4 + 3] = s.w; }\n"
    /* the same index twice in an address, with a step the arguments give */
    "kernel void twice(device const char *in [[buffer(0)]], device float *out [[buffer(1)]], constant A &a [[buffer(2)]], uint i [[thread_position_in_grid]]) {\n"
    "  float4 s = 0; for (int k = 0, p = a.r; k < a.w; k++, p += a.h) s = s * 0.5f + float4(*(device const packed_float4 *)(in + p * 4 + p + int(i) * 16)); out[i * 4] = s.x; out[i * 4 + 1] = s.y; out[i * 4 + 2] = s.z; out[i * 4 + 3] = s.w; }\n"
    "kernel void product(device const char *in [[buffer(0)]], device float *out [[buffer(1)]], constant A &a [[buffer(2)]], uint i [[thread_position_in_grid]]) {\n"
    "  float4 s = 0; for (int k = 0, p = a.r * int(i & 3); k < a.w; k++, p += a.h) s = s * 0.5f + float4(*(device const packed_float4 *)(in + p * (p + a.n) + int(i) * 16)); out[i * 4] = s.x; out[i * 4 + 1] = s.y; out[i * 4 + 2] = s.z; out[i * 4 + 3] = s.w; }\n"
    /* what one side of a barrier writes to threadgroup memory, the other reads */
    "kernel void exchange(device const float *in [[buffer(0)]], device float *out [[buffer(1)]], constant A &a [[buffer(2)]], threadgroup float *t [[threadgroup(0)]], uint i [[thread_position_in_grid]], uint l [[thread_index_in_threadgroup]], uint n [[threads_per_threadgroup]]) {\n"
    "  float v = in[i % a.n]; for (uint r = 1; r < 9; r++) { t[l] = v; threadgroup_barrier(mem_flags::mem_threadgroup); v = v * 0.5f + t[(l + r * 5) % n]; threadgroup_barrier(mem_flags::mem_threadgroup); } out[i] = v; }\n"
    "kernel void handover(device float *in [[buffer(0)]], device float *out [[buffer(1)]], constant A &a [[buffer(2)]], uint i [[thread_position_in_grid]], uint l [[thread_index_in_threadgroup]], uint n [[threads_per_threadgroup]]) {\n"
    "  uint g = i - l; float v = float(i % 97); for (uint r = 1; r < 9; r++) { in[i] = v; threadgroup_barrier(mem_flags::mem_device); v = v * 0.5f + in[g + (l + r * 5) % n]; threadgroup_barrier(mem_flags::mem_device); } out[i] = v; }\n";

struct A { int n, w, h, r; };
enum { N = 8192, IN = 1 << 16 };
static int failed;

static void check(const char *what, const float *got, const float *want, int n)
{
    int bad = 0;
    for (int i = 0; i < n; ++i) {
        const float d = fabsf(got[i] - want[i]);
        if (!(d <= 1e-4f * fmaxf(1, fabsf(want[i]))) && bad++ < 3) printf("  %s [%d]: %g, not %g\n", what, i, got[i], want[i]);
    }
    printf("%s: %s\n", bad ? "FAIL" : "PASS", what);
    failed += bad != 0;
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        id<MTLDevice> dev = nil;
        const char *name = argc > 1 ? argv[1] : "NVIDIA";
        for (id<MTLDevice> d in MTLCopyAllDevices())
            if (strstr(d.name.UTF8String, name)) dev = d;
        if (!dev) return printf("no device with %s in its name\n", name), 1;
        NSError *e = nil;
        id<MTLLibrary> lib = [dev newLibraryWithSource:@(kSource) options:nil error:&e];
        if (!lib) return printf("%s\n", e.description.UTF8String), 1;
        id<MTLCommandQueue> q = [dev newCommandQueue];
        printf("%s\n", dev.name.UTF8String);
        id<MTLBuffer> in = [dev newBufferWithLength:IN * 4 options:0], out = [dev newBufferWithLength:N * 16 options:0], ix = [dev newBufferWithLength:IN * 4 options:0];
        float *f = in.contents, *o = out.contents, *w = malloc(N * 16);
        uint32_t *x = ix.contents;
        for (int i = 0; i < IN; ++i) f[i] = (i * 37 % 1001) / 64.0f, x[i] = (uint32_t)(i * 2654435761u >> 8) % 4096;
        void (^run)(const char *, struct A, MTLSize, MTLSize) = ^(const char *name, struct A a, MTLSize grid, MTLSize group) {
            NSError *err = nil;
            id<MTLComputePipelineState> p = [dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@(name)] error:&err];
            memset(o, 0xff, N * 16);
            id<MTLCommandBuffer> c = [q commandBuffer];
            id<MTLComputeCommandEncoder> en = [c computeCommandEncoder];
            [en setComputePipelineState:p];
            [en setBuffer:in offset:0 atIndex:0];
            [en setBuffer:out offset:0 atIndex:1];
            [en setBytes:&a length:sizeof a atIndex:2];
            [en setBuffer:ix offset:0 atIndex:3];
            [en setThreadgroupMemoryLength:(group.width * 4 + 15) & ~15 atIndex:0];
            [en dispatchThreads:grid threadsPerThreadgroup:group];
            [en endEncoding];
            [c commit];
            [c waitUntilCompleted];
            if (c.error) printf("  %s: %s\n", name, c.error.description.UTF8String);
        };
        struct A a = {4096, 96, 80, 2};

        run("sum", a, MTLSizeMake(N, 1, 1), MTLSizeMake(64, 1, 1));
        for (int i = 0; i < N; ++i) {
            float s = 0, last = -1;
            int k = 0, n = i % 19 - 1;
            for (; k < n; k++) last = f[(i * 7 + k) % a.n], s += last * (k + 1);
            w[i * 4] = s, w[i * 4 + 1] = last, w[i * 4 + 2] = k, w[i * 4 + 3] = n;
        }
        check("loop with a run-time end", o, w, N * 4);

        run("indirect", a, MTLSizeMake(N, 1, 1), MTLSizeMake(32, 1, 1));
        for (int i = 0; i < N; ++i) {
            float s = 1;
            uint32_t k = i % 23;
            do s = s * 0.5f + f[x[(i + k) % a.n]]; while (k-- != 0);
            w[i] = s;
        }
        check("two loads a round", o, w, N);

        run("chase", a, MTLSizeMake(N, 1, 1), MTLSizeMake(32, 1, 1));
        for (int i = 0; i < N; ++i) {
            uint32_t p = i % a.n, k = 0;
            while (x[p] % 5 != 0 && k < 40) p = x[p], k++;
            w[i] = (float)p + f[p] + (float)k * 1000;
        }
        check("an end that is read", o, w, N);

        for (a.r = 0; a.r < 4; a.r++) {
            char t[64];
            run("guarded", a, MTLSizeMake(a.w, a.h, 1), MTLSizeMake(32, 2, 1));
            for (int j = 0; j < a.w * a.h; ++j) {
                float s = 0;
                for (int dy = -a.r; dy <= a.r; dy++)
                    for (int dx = -a.r; dx <= a.r; dx++) {
                        const int px = j % a.w + dx, py = j / a.w + dy;
                        const float v = px >= 0 && py >= 0 && px < a.w && py < a.h ? f[py * a.w + px] : 0;
                        const float u = px < 0 || px >= a.w ? 3 : f[j / a.w * a.w + px];
                        s = s * 0.75f + v + 2 * u;
                    }
                w[j] = s;
            }
            snprintf(t, sizeof t, "guarded loads, radius %d", a.r);
            check(t, o, w, a.w * a.h);
        }

        const struct A strides[] = {{0, 16, 256, 0}, {0, 16, 256, 32}, {0, 16, 256, 4}, {0, 4, 256, 0}, {0, 16, 20, 8}, {0, 20, 1040, 16}, {0, 32, 16, 12}};
        for (int k = 0; k < 7; ++k) {
            const struct A s = strides[k];
            char t[64];
            const int n = s.w == 32 ? N - 4 : N; /* the last ones would read past the buffer */
            run("strided", s, MTLSizeMake(n, 1, 1), MTLSizeMake(64, 1, 1));
            for (int i = 0; i < n; ++i)
                for (int c = 0; c < 4; ++c) {
                    float v = 0;
                    for (int j = 0; j < 6; j++) v = v * 0.5f + f[(i * s.w + j * s.h + s.r) / 4 + c];
                    w[i * 4 + c] = v;
                }
            snprintf(t, sizeof t, "vectors %d and %d bytes apart from %d", s.w, s.h, s.r);
            check(t, o, w, n * 4);
        }

        const struct A steps[] = {{0, 5, 4, 0}, {0, 5, 4, 4}, {0, 5, 16, 0}, {0, 5, 16, 4}, {16, 5, 2, 2}, {4, 5, 4, 4}, {16, 5, 16, 16}};
        for (int k = 0; k < 14; ++k) {
            const struct A s = steps[k / 2];
            char t[64];
            if (k % 2 ? (s.n | s.h | s.r) & 1 : (s.h | s.r) & 3) continue; /* not at whole words */
            run(k % 2 ? "product" : "twice", s, MTLSizeMake(2048, 1, 1), MTLSizeMake(64, 1, 1));
            for (int i = 0; i < 2048; ++i)
                for (int c = 0; c < 4; ++c) {
                    float v = 0;
                    for (int j = 0, p = k % 2 ? s.r * (i & 3) : s.r; j < 5; j++, p += s.h)
                        v = v * 0.5f + f[(k % 2 ? p * (p + s.n) : p * 5) / 4 + i * 4 + c];
                    w[i * 4 + c] = v;
                }
            snprintf(t, sizeof t, "%s, from %d by %d, + %d", k % 2 ? "an index times itself" : "an index used twice", s.r, s.h, s.n);
            check(t, o, w, 2048 * 4);
        }

        a = (struct A){4096, 0, 0, 0};
        for (int g = 32; g <= 512; g *= 2)
            for (int m = 0; m < 2; ++m) {
                char t[64];
                float v[512], u[512];
                run(m ? "handover" : "exchange", a, MTLSizeMake(N, 1, 1), MTLSizeMake(g, 1, 1));
                for (int s = 0; s < N; s += g) {
                    for (int l = 0; l < g; ++l) v[l] = m ? (s + l) % 97 : f[(s + l) % a.n];
                    for (int r = 1; r < 9; ++r) {
                        memcpy(u, v, sizeof u);
                        for (int l = 0; l < g; ++l) v[l] = u[l] * 0.5f + u[(l + r * 5) % g];
                    }
                    memcpy(w + s, v, g * 4);
                }
                snprintf(t, sizeof t, "%s memory across barriers, %d threads", m ? "device" : "threadgroup", g);
                check(t, o, w, N);
                for (int i = 0; i < IN; ++i) f[i] = (i * 37 % 1001) / 64.0f;
            }
        printf("%d failed\n", failed);
    }
    return failed != 0;
}
