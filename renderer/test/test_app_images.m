// SPDX-License-Identifier: MIT
// Kernels that declare images they never reach: the driver must still upload the last one's descriptor. Before
// radeonsi/air-image-count.patch it could leave that one out, and the store went wherever stale memory said: it can
// hang the card, so don't run this on an older build.
// clang -O2 -fobjc-arc -framework Metal -framework Foundation -framework CoreGraphics test_app_images.m -o test_app_images
#import <Metal/Metal.h>
#include <stdio.h>
#include <string.h>

enum { SIDE = 32 };

/* Stores 1 + i in each image i of `reached`, of the first `count`; the others are only declared. Returns the wrong ones. */
static unsigned run(id<MTLDevice> d, id<MTLCommandQueue> q, unsigned count, unsigned reached) {
    NSMutableString *source = [NSMutableString stringWithString:@"#include <metal_stdlib>\nusing namespace metal;\nkernel void store("];
    for (unsigned i = 0; i < count; i++) [source appendFormat:@"texture2d<uint, access::write> t%u [[texture(%u)]], ", i, i];
    [source appendString:@"uint2 at [[thread_position_in_grid]]) {"];
    for (unsigned i = 0; i < count; i++) if (reached >> i & 1) [source appendFormat:@" t%u.write(uint4(%u), at);", i, i + 1];
    [source appendString:@" }"];
    NSError *e = nil;
    id<MTLLibrary> l = [d newLibraryWithSource:source options:nil error:&e];
    id<MTLComputePipelineState> p = l ? [d newComputePipelineStateWithFunction:[l newFunctionWithName:@"store"] error:&e] : nil;
    if (!p) return printf("%s\n", e.description.UTF8String), ~0u;
    MTLTextureDescriptor *t = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR32Uint width:SIDE height:SIDE mipmapped:NO];
    t.usage = MTLTextureUsageShaderWrite | MTLTextureUsageShaderRead;
    t.storageMode = MTLStorageModeShared;
    static uint32_t texels[SIDE * SIDE];
    NSMutableArray<id<MTLTexture>> *to = [NSMutableArray new];
    memset(texels, 0, sizeof texels);
    for (unsigned i = 0; i < count; i++) {
        [to addObject:[d newTextureWithDescriptor:t]];
        [to[i] replaceRegion:MTLRegionMake2D(0, 0, SIDE, SIDE) mipmapLevel:0 withBytes:texels bytesPerRow:SIDE * 4];
    }
    id<MTLCommandBuffer> c = [q commandBuffer];
    id<MTLComputeCommandEncoder> en = [c computeCommandEncoder];
    [en setComputePipelineState:p];
    for (unsigned i = 0; i < count; i++) [en setTexture:to[i] atIndex:i];
    [en dispatchThreads:MTLSizeMake(SIDE, SIDE, 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];
    [en endEncoding];
    [c commit];
    [c waitUntilCompleted];
    if (c.error) return printf("%s\n", c.error.description.UTF8String), ~0u;
    unsigned wrong = 0;
    for (unsigned i = 0; i < count; i++) {
        [to[i] getBytes:texels bytesPerRow:SIDE * 4 fromRegion:MTLRegionMake2D(0, 0, SIDE, SIDE) mipmapLevel:0];
        for (unsigned k = 0; k < SIDE * SIDE; k++) if (texels[k] != (reached >> i & 1 ? i + 1 : 0)) wrong |= 1u << i;
    }
    return wrong;
}

int main(void) {
    @autoreleasepool {
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        id<MTLCommandQueue> q = [d newCommandQueue];
        printf("device: %s\n", d.name.UTF8String);
        /* 5, 6, 7 and 10 of 11 is the kernel in FSR 2 that found this */
        static const unsigned kinds[][2] = {{1, 1}, {3, 5}, {3, 4}, {5, 0x11}, {8, 0x81}, {11, 0x4e0}, {16, 0x8001}, {16, 0xffff}};
        int failed = 0;
        for (unsigned i = 0; i < sizeof kinds / sizeof *kinds; i++) @autoreleasepool {
            const unsigned wrong = run(d, q, kinds[i][0], kinds[i][1]);
            printf("%s %u images declared, 0x%x reached: 0x%x wrong\n", wrong ? "FAIL" : "PASS", kinds[i][0], kinds[i][1], wrong);
            failed += !!wrong;
        }
        return !!failed;
    }
}
