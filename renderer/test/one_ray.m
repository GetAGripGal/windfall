/*
 * SPDX-License-Identifier: MIT
 * The smallest ray tracing there is, for a card that has never done any: one opaque triangle, one ray in one thread.
 *   clang -O2 -fobjc-arc one_ray.m -framework Foundation -framework Metal -o one_ray
 *   ./one_ray one_ray.metallib hit|miss|behind|back [NAME]     NAME: a part of another device's name than the system's
 */
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <stdio.h>
#include <string.h>

struct one { float o[3], tmin, d[3], tmax; };
struct met { uint32_t type, primitive, front; float t, u, v; uint32_t ran; };

static int finish(id<MTLCommandBuffer> c, const char *what) {
    [c commit];
    [c waitUntilCompleted];
    printf("%s: status %lu%s%s\n", what, (unsigned long)c.status, c.error ? ", " : "", c.error ? c.error.localizedDescription.UTF8String : "");
    return c.status != MTLCommandBufferStatusCompleted;
}
int main(int argc, char **argv) {
    @autoreleasepool {
        setvbuf(stdout, NULL, _IOLBF, 0);
        if (argc != 3 && argc != 4) return fprintf(stderr, "usage: %s one_ray.metallib hit|miss|behind|back [NAME]\n", argv[0]), 2;
        id<MTLDevice> dev = argc == 3 ? MTLCreateSystemDefaultDevice() : nil;
        if (argc == 4)
            for (id<MTLDevice> d in MTLCopyAllDevices())
                if (strstr(d.name.UTF8String, argv[3])) dev = d;
        if (!dev) return puts("no such device"), 3;
        printf("device: %s, ray tracing %d\n", dev.name.UTF8String, dev.supportsRaytracing);
        if (!dev.supportsRaytracing) return 3;
        NSError *error = nil;
        id<MTLLibrary> lib = [dev newLibraryWithURL:[NSURL fileURLWithPath:@(argv[1])] error:&error];
        id<MTLFunction> f = [lib newFunctionWithName:@"one_ray"];
        id<MTLComputePipelineState> pipe = f ? [dev newComputePipelineStateWithFunction:f error:&error] : nil;
        if (!pipe) return printf("no kernel: %s\n", error.localizedDescription.UTF8String), 1;
        /* unequal sides, so that u, v and the corners' order can't be mistaken; the ray goes along +z */
        static const float corners[9] = {0, 0, 5, 4, 0, 5, 0, 2, 5};
        struct one r = {{1, 0.5f, 0}, 0, {0, 0, 1}, 100}; /* u 0.25, v 0.25, at 5 */
        if (!strcmp(argv[2], "miss")) r.o[0] = 3, r.o[1] = 1.5f;
        else if (!strcmp(argv[2], "behind")) r.o[2] = 9;             /* the triangle is behind the ray's start */
        else if (!strcmp(argv[2], "back")) r.o[2] = 9, r.d[2] = -1; /* the other side of it, at 4 */
        else if (strcmp(argv[2], "hit")) return fprintf(stderr, "hit, miss, behind or back\n"), 2;
        id<MTLBuffer> v = [dev newBufferWithBytes:corners length:sizeof corners options:MTLResourceStorageModeShared];
        id<MTLBuffer> to = [dev newBufferWithLength:sizeof(struct met) options:MTLResourceStorageModeShared];
        MTLAccelerationStructureTriangleGeometryDescriptor *t = [MTLAccelerationStructureTriangleGeometryDescriptor descriptor];
        t.vertexBuffer = v, t.vertexStride = 12, t.triangleCount = 1, t.opaque = YES;
        MTLPrimitiveAccelerationStructureDescriptor *d = [MTLPrimitiveAccelerationStructureDescriptor descriptor];
        d.geometryDescriptors = @[t];
        const MTLAccelerationStructureSizes sizes = [dev accelerationStructureSizesWithDescriptor:d];
        id<MTLAccelerationStructure> as = [dev newAccelerationStructureWithSize:sizes.accelerationStructureSize];
        id<MTLBuffer> scratch = [dev newBufferWithLength:sizes.buildScratchBufferSize + 16 options:MTLResourceStorageModePrivate];
        id<MTLCommandQueue> queue = [dev newCommandQueue];
        id<MTLCommandBuffer> c = [queue commandBuffer];
        id<MTLAccelerationStructureCommandEncoder> b = [c accelerationStructureCommandEncoder];
        [b buildAccelerationStructure:as descriptor:d scratchBuffer:scratch scratchBufferOffset:0];
        [b endEncoding];
        if (finish(c, "build")) return 1;
        c = [queue commandBuffer];
        id<MTLComputeCommandEncoder> e = [c computeCommandEncoder];
        [e setComputePipelineState:pipe];
        [e setBuffer:to offset:0 atIndex:0];
        [e setBytes:&r length:sizeof r atIndex:1];
        [e setAccelerationStructure:as atBufferIndex:2];
        [e dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
        [e endEncoding];
        if (finish(c, "ray")) return 1;
        const struct met *m = to.contents;
        printf("%s: type %u, distance %.9g, u %.9g, v %.9g, primitive %u, front %u, ran %x\n", argv[2], m->type, m->t, m->u, m->v, m->primitive,
               m->front, m->ran);
        return m->ran != 0x600dcafe;
    }
}
