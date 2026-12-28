// SPDX-License-Identifier: MIT
// An argument buffer copied whole into a local, one of its textures replaced there and one read back, both at run-time places.
// Prints PASS or FAIL:
// clang -fobjc-arc -O2 -framework Metal -framework Foundation -framework CoreGraphics test_app_argbuf.m -o argbuf && windfall-mac draw ./argbuf
#import <Metal/Metal.h>
#import <Foundation/Foundation.h>
static NSString *const source = @
"#include <metal_stdlib>\n using namespace metal;\n"
"struct Set { texture2d<float> base, other; array<texture2d<float>, 2> layers; float4 scale; };\n"
"kernel void copied(constant Set &set [[buffer(0)]], constant uint2 &at [[buffer(1)]], device float4 *out [[buffer(2)]], uint i [[thread_position_in_grid]]) {\n"
"  Set own = set;\n"
"  own.layers[at.x & 1] = set.other;\n"
"  out[i] = own.layers[at.y & 1].read(uint2(i & 1, 0)) * own.scale;\n"
"}\n";
int main(void) { @autoreleasepool {
    id<MTLDevice> d = MTLCreateSystemDefaultDevice();
    printf("%s\n", d.name.UTF8String);
    NSError *err = nil;
    id<MTLLibrary> lib = [d newLibraryWithSource:source options:nil error:&err];
    id<MTLFunction> fn = [lib newFunctionWithName:@"copied"];
    id<MTLComputePipelineState> ps = fn ? [d newComputePipelineStateWithFunction:fn error:&err] : nil;
    if (!ps) { printf("FAIL pipeline: %s\n", err.description.UTF8String); return 1; }
    id<MTLArgumentEncoder> enc = [fn newArgumentEncoderWithBufferIndex:0];
    id<MTLBuffer> set = [d newBufferWithLength:enc.encodedLength options:0], out = [d newBufferWithLength:64 options:0];
    [enc setArgumentBuffer:set offset:0];
    id<MTLTexture> t[4];
    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA32Float width:2 height:1 mipmapped:NO];
    for (int i = 0; i < 4; i++) {
        float px[8];
        for (int k = 0; k < 8; k++) px[k] = 8 * i + 1 + k;
        t[i] = [d newTextureWithDescriptor:td];
        [t[i] replaceRegion:MTLRegionMake2D(0, 0, 2, 1) mipmapLevel:0 withBytes:px bytesPerRow:32];
        [enc setTexture:t[i] atIndex:i];
    }
    memcpy([enc constantDataAtIndex:4], (float[4]){1, 2, 3, 4}, 16);
    int bad = 0;
    id<MTLCommandQueue> q = [d newCommandQueue];
    for (uint32_t p = 0; p < 4; p++) {
        const uint32_t at[2] = {p >> 1, p & 1};
        id<MTLCommandBuffer> c = [q commandBuffer];
        id<MTLComputeCommandEncoder> k = [c computeCommandEncoder];
        [k setComputePipelineState:ps]; [k setBuffer:set offset:0 atIndex:0]; [k setBytes:at length:8 atIndex:1]; [k setBuffer:out offset:0 atIndex:2];
        [k useResources:t count:4 usage:MTLResourceUsageRead];
        [k dispatchThreads:MTLSizeMake(4, 1, 1) threadsPerThreadgroup:MTLSizeMake(4, 1, 1)]; [k endEncoding];
        [c commit]; [c waitUntilCompleted];
        const float *o = out.contents;
        const uint32_t want = at[0] == at[1] ? 1 : 2 + at[1];
        int wrong = 0;
        for (int w = 0; w < 16; w++) wrong += o[w] != (float)((8 * want + 1 + w % 8) * (w % 4 + 1));
        printf("%s replaced %u, read %u: %d words wrong, first %g\n", wrong ? "FAIL" : "PASS", at[0], at[1], wrong, o[0]);
        bad |= wrong;
    }
    return bad != 0;
} }
