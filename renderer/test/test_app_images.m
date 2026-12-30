// SPDX-License-Identifier: MIT
// Kernels that declare images they never reach: the driver must still upload the last one's descriptor. Before
// radeonsi/mesa-image-count.patch it could leave that one out, and the store went wherever stale memory said: it can
// hang the card, so don't run this on an older build.
// clang -O2 -fobjc-arc -framework Metal -framework Foundation -framework CoreGraphics test_app_images.m -o test_app_images
#import <Metal/Metal.h>
#include <stdio.h>
#include <string.h>

enum { SIDE = 32 };

/* Stores 1 + i in each image i of `reached`, of the first `count`; the others are only declared. `size` images from `array`
 * on are one array, whose index the shader reads from a buffer. Returns the wrong ones. */
static unsigned run(id<MTLDevice> d, id<MTLCommandQueue> q, unsigned count, unsigned reached, unsigned array, unsigned size, int fragment) {
    NSMutableString *source = [NSMutableString stringWithString:@"#include <metal_stdlib>\nusing namespace metal;\n"
        "vertex float4 corner(uint i [[vertex_id]]) { return float4(i & 1 ? 3 : -1, i & 2 ? 3 : -1, 0, 1); }\n"];
    [source appendString:fragment ? @"fragment void store(float4 place [[position]], " : @"kernel void store(uint2 at [[thread_position_in_grid]], "];
    for (unsigned i = 0; i < count; i++) {
        if (i - array >= size) [source appendFormat:@"texture2d<uint, access::write> t%u [[texture(%u)]], ", i, i];
        else if (i == array) [source appendFormat:@"array<texture2d<uint, access::write>, %u> many [[texture(%u)]], ", size, i];
    }
    [source appendString:@"constant uint *which [[buffer(0)]]) {"];
    if (fragment) [source appendString:@" uint2 at = uint2(place.xy);"];
    for (unsigned i = 0; i < count; i++) {
        if (!(reached >> i & 1)) continue;
        if (i - array >= size) [source appendFormat:@" t%u.write(uint4(%u), at);", i, i + 1];
        else [source appendFormat:@" many[which[%u]].write(uint4(%u), at);", i, i + 1];
    }
    [source appendString:@" }"];
    uint32_t which[16];
    for (unsigned i = 0; i < 16; i++) which[i] = i - array;
    NSError *e = nil;
    id<MTLLibrary> l = [d newLibraryWithSource:source options:nil error:&e];
    id<MTLComputePipelineState> p = nil;
    id<MTLRenderPipelineState> draw = nil;
    if (l && fragment) {
        MTLRenderPipelineDescriptor *rp = [MTLRenderPipelineDescriptor new];
        rp.vertexFunction = [l newFunctionWithName:@"corner"];
        rp.fragmentFunction = [l newFunctionWithName:@"store"];
        rp.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
        rp.colorAttachments[0].writeMask = MTLColorWriteMaskNone;
        draw = [d newRenderPipelineStateWithDescriptor:rp error:&e];
    } else if (l) p = [d newComputePipelineStateWithFunction:[l newFunctionWithName:@"store"] error:&e];
    if (!p && !draw) return printf("%s\n", e.description.UTF8String), ~0u;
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
    if (fragment) {
        t.pixelFormat = MTLPixelFormatBGRA8Unorm;
        t.usage = MTLTextureUsageRenderTarget;
        MTLRenderPassDescriptor *r = [MTLRenderPassDescriptor renderPassDescriptor];
        r.colorAttachments[0].texture = [d newTextureWithDescriptor:t];
        r.colorAttachments[0].loadAction = MTLLoadActionClear;
        id<MTLRenderCommandEncoder> en = [c renderCommandEncoderWithDescriptor:r];
        [en setRenderPipelineState:draw];
        for (unsigned i = 0; i < count; i++) [en setFragmentTexture:to[i] atIndex:i];
        [en setFragmentBytes:which length:sizeof which atIndex:0];
        [en drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        [en endEncoding];
    } else {
        id<MTLComputeCommandEncoder> en = [c computeCommandEncoder];
        [en setComputePipelineState:p];
        for (unsigned i = 0; i < count; i++) [en setTexture:to[i] atIndex:i];
        [en setBytes:which length:sizeof which atIndex:0];
        [en dispatchThreads:MTLSizeMake(SIDE, SIDE, 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];
        [en endEncoding];
    }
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
        static const struct { unsigned count, reached, array, size; } kinds[] = {
            {1, 1, 0, 0}, {3, 5, 0, 0}, {3, 4, 0, 0}, {5, 0x11, 0, 0}, {8, 0x81, 0, 0}, {11, 0x4e0, 0, 0}, {16, 0x8001, 0, 0},
            {16, 0xffff, 0, 0}, {12, 0x415, 0, 0} /* the last is unreached, too */, {4, 3, 0, 0},
            {8, 0xff, 2, 4}, {8, 0x95, 2, 4}, {12, 0x8c1, 6, 4}, {16, 0x9ff1, 4, 9}, {6, 0x3c, 2, 4},
        };
        int failed = 0;
        for (int fragment = 0; fragment < 2; fragment++) for (unsigned i = 0; i < sizeof kinds / sizeof *kinds; i++) @autoreleasepool {
            const unsigned wrong = run(d, q, kinds[i].count, kinds[i].reached, kinds[i].array, kinds[i].size, fragment);
            printf("%s %s: %u images declared, 0x%x reached, %u in an array: 0x%x wrong\n", wrong ? "FAIL" : "PASS",
                   fragment ? "fragment" : "kernel", kinds[i].count, kinds[i].reached, kinds[i].size, wrong);
            failed += !!wrong;
        }
        return !!failed;
    }
}
