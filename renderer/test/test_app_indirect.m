// SPDX-License-Identifier: MIT
// Dispatches whose group count a kernel wrote just before: the count that threads see, which groups run, none at all, in shared and
// private buffers, and one that the app writes over. Prints PASS or FAIL for each case:
// clang -fobjc-arc -O2 -framework Metal -framework Foundation -framework CoreGraphics test_app_indirect.m -o indirect && windfall-mac draw ./indirect
#import <Metal/Metal.h>
#define N 65536
int main(void) { @autoreleasepool {
    setvbuf(stdout, NULL, _IOLBF, 0);
    id<MTLDevice> d = MTLCreateSystemDefaultDevice(); printf("%s\n", d.name.UTF8String); id<MTLCommandQueue> q = [d newCommandQueue]; NSError *err = nil;
    id<MTLLibrary> l = [d newLibraryWithSource:@"#include <metal_stdlib>\nusing namespace metal;\n"
        "kernel void count(device uint *a [[buffer(0)]], constant uint4 &v [[buffer(1)]], uint i [[thread_position_in_grid]]) { a[v.w + i] = v[i]; }\n"
        "kernel void mark(device atomic_uint *o [[buffer(0)]], uint3 g [[threadgroup_position_in_grid]], uint3 n [[threadgroups_per_grid]], uint3 t [[threads_per_grid]], uint i [[thread_index_in_threadgroup]]) {\n"
        " atomic_fetch_add_explicit(&o[16 + g.x + g.y * n.x + g.z * n.x * n.y], 1, memory_order_relaxed); if (i == 0) { atomic_store_explicit(&o[0], n.x, memory_order_relaxed); atomic_store_explicit(&o[1], n.y, memory_order_relaxed); atomic_store_explicit(&o[2], n.z, memory_order_relaxed); atomic_store_explicit(&o[3], t.x, memory_order_relaxed); atomic_store_explicit(&o[4], t.y, memory_order_relaxed); } }" options:nil error:&err];
    if (!l) { printf("FAIL %s\n", err.description.UTF8String); return 1; }
    id<MTLComputePipelineState> count = [d newComputePipelineStateWithFunction:[l newFunctionWithName:@"count"] error:&err], mark = [d newComputePipelineStateWithFunction:[l newFunctionWithName:@"mark"] error:&err];
    const uint32_t cases[][4] = {{7, 5, 3, 0}, {1, 1, 1, 3}, {0, 4, 4, 5}, {900, 1, 1, 64}, {3, 70, 2, 1000}};
    for (int priv = 0; priv < 2; priv++) for (int over = 0; over < 2 - priv; over++) {
        id<MTLBuffer> a = [d newBufferWithLength:N options:priv ? MTLResourceStorageModePrivate : MTLResourceStorageModeShared];
        for (unsigned k = 0; k < 5; k++) for (unsigned round = 0; round < 3; round++) {
            uint32_t v[4]; memcpy(v, cases[k], 16); if (v[0]) v[0] += round;
            id<MTLBuffer> o = [d newBufferWithLength:N options:MTLResourceStorageModeShared]; memset(o.contents, 0, N);
            id<MTLCommandBuffer> c = [q commandBuffer]; id<MTLComputeCommandEncoder> e = [c computeCommandEncoder];
            [e setComputePipelineState:count]; [e setBuffer:a offset:0 atIndex:0]; [e setBytes:v length:16 atIndex:1]; [e dispatchThreads:MTLSizeMake(3, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
            if (over) { [e endEncoding]; [c commit]; [c waitUntilCompleted]; v[0] = 2, v[1] = 3, v[2] = 1; memcpy((uint32_t *)a.contents + v[3], v, 12); c = [q commandBuffer]; e = [c computeCommandEncoder]; }
            [e setComputePipelineState:mark]; [e setBuffer:o offset:0 atIndex:0]; [e dispatchThreadgroupsWithIndirectBuffer:a indirectBufferOffset:v[3] * 4 threadsPerThreadgroup:MTLSizeMake(8, 4, 1)];
            [e endEncoding]; [c commit]; [c waitUntilCompleted];
            const uint32_t *p = o.contents, total = v[0] * v[1] * v[2]; int bad = 0; for (uint32_t i = 16; i < N / 4; i++) bad += p[i] != (i - 16 < total ? 32u : 0u);
            const int seen = total ? p[0] == v[0] && p[1] == v[1] && p[2] == v[2] && p[3] == v[0] * 8 && p[4] == v[1] * 4 : !p[0] && !p[3];
            printf("%s %s%s, %ux%ux%u groups: %d wrong, count %s\n", bad || !seen ? "FAIL" : "PASS", priv ? "private" : "shared", over ? ", written over by the app" : "", v[0], v[1], v[2], bad, seen ? "right" : "wrong");
        }
    }
} return 0; }
