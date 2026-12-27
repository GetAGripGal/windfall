/* SPDX-License-Identifier: MIT */
/*
 * Draws a small 3D scene off screen with the default Metal device and checks its pixels, checks textures that differ from
 * pixel to pixel, then times a larger scene:
 *   ./windfall-3d-test                                              on the Mac's own GPU
 *   WINDFALL_DEFAULT_DEVICE=1 ./windfall-mac draw ./windfall-3d-test   on the card
 * --out FILE.ppm writes the scene, and FILE.ppm.load.ppm the first load's last frame, to compare the two.
 */
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <math.h>
#include <objc/runtime.h>
#include <simd/simd.h>

static NSString *const kSource = @"#include <metal_stdlib>\n"
    "using namespace metal;\n"
    "struct Out { float4 position [[position]]; float3 color; };\n"
    "vertex Out flat_vertex(uint v [[vertex_id]], constant packed_float4 *p [[buffer(0)]], constant packed_float4 *c [[buffer(1)]]) {\n"
    "    Out o; o.position = float4(p[v]); o.color = float4(c[v / 3]).rgb; return o; }\n"
    "vertex Out cube_vertex(uint v [[vertex_id]], uint i [[instance_id]], constant float4x4 &view [[buffer(0)]], constant float &t [[buffer(1)]]) {\n"
    "    const uint b = 1u << v; const float3 corner = select(float3(-1), float3(1), (uint3(0x287a, 0x02af, 0x31e3) & b) != 0);\n" /* a box as one strip */
    "    float a = t + i * 0.37; float3 q = float3(corner.x * cos(a) - corner.z * sin(a), corner.y, corner.x * sin(a) + corner.z * cos(a));\n"
    "    float3 at = float3(int(i % 40) - 20, int(i / 40 % 25) - 12, -40.0 - float(i / 1000) * 3);\n"
    "    Out o; o.position = view * float4(q * 0.4 + at, 1); o.color = 0.5 + 0.5 * corner; return o; }\n"
    "fragment float4 color_fragment(Out in [[stage_in]]) { return float4(in.color, 1); }\n"
    "fragment float4 lit_fragment(Out in [[stage_in]]) {\n"
    "    float3 c = in.color; for (int k = 0; k < 24; ++k) c = fract(c * 1.7 + sin(c.yzx * 3.1)); return float4(c, 1); }\n"
    "vertex Out screen_vertex(uint v [[vertex_id]], constant float &t [[buffer(1)]]) {\n"
    "    Out o; o.position = float4(v == 1 ? 3 : -1, v == 2 ? 3 : -1, 0.5, 1); o.color = float3(o.position.xy, t); return o; }\n"
    "fragment float4 heavy_fragment(Out in [[stage_in]]) {\n"
    "    float3 c = in.color; for (int k = 0; k < 2000; ++k) c = fract(c * 1.7 + sin(c.yzx * 3.1)); return float4(c, 1); }\n"
    /* each pixel picks its texture, so the pixels beside it use others */
    "constexpr sampler smooth_sampler(filter::linear, mip_filter::linear, address::repeat);\n"
    "fragment float4 level_fragment(float4 at [[position]], array<texture2d<float>, 17> t [[texture(0)]]) {\n"
    "    return t[uint(at.x) % 17].calculate_clamped_lod(smooth_sampler, at.xy / 4); }\n"
    "fragment float4 sample_fragment(float4 at [[position]], array<texture2d<float>, 17> t [[texture(0)]]) {\n"
    "    return t[uint(at.x) % 17].sample(smooth_sampler, at.xy / 4).r * 2.55; }\n";

static int fail(NSString *what, NSError *e) {
    printf("FAIL %s: %s\n", what.UTF8String, e ? e.localizedDescription.UTF8String : "nothing came back");
    return 1;
}

static id<MTLTexture> target(id<MTLDevice> dev, MTLPixelFormat format, NSUInteger w, NSUInteger h, MTLStorageMode mode) {
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:w height:h mipmapped:NO];
    d.usage = MTLTextureUsageRenderTarget;
    d.storageMode = mode;
    return [dev newTextureWithDescriptor:d];
}

static MTLRenderPassDescriptor *pass(id<MTLTexture> color, id<MTLTexture> depth) {
    MTLRenderPassDescriptor *p = [MTLRenderPassDescriptor renderPassDescriptor];
    p.colorAttachments[0].texture = color;
    p.colorAttachments[0].loadAction = MTLLoadActionClear;
    p.colorAttachments[0].storeAction = MTLStoreActionStore;
    p.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0.5, 1);
    p.depthAttachment.texture = depth;
    p.depthAttachment.loadAction = MTLLoadActionClear;
    p.depthAttachment.storeAction = MTLStoreActionDontCare;
    p.depthAttachment.clearDepth = 1;
    return p;
}

// 17 textures of 4, 8 or 16 texels with 100 times the level's number in each texel. At a quarter of a texture a pixel, the
// level is 0, 1 or 2, by the size. One shader asks for the level, one samples.
static bool pixel_textures(id<MTLDevice> dev, id<MTLLibrary> lib, id<MTLCommandQueue> queue) {
    enum { kSide = 68, kCount = 17 };
    id<MTLTexture> textures[kCount];
    for (unsigned i = 0; i < kCount; ++i) {
        const unsigned size = 4u << i % 3;
        MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR8Unorm width:size height:size mipmapped:YES];
        d.mipmapLevelCount = 3;
        d.storageMode = MTLStorageModeShared;
        textures[i] = [dev newTextureWithDescriptor:d];
        for (unsigned level = 0; level < 3; ++level) {
            uint8_t texels[16 * 16];
            memset(texels, (int)level * 100, sizeof texels);
            [textures[i] replaceRegion:MTLRegionMake2D(0, 0, size >> level, size >> level) mipmapLevel:level withBytes:texels bytesPerRow:size >> level];
        }
    }
    bool good = true;
    for (NSString *name in @[ @"level_fragment", @"sample_fragment" ]) {
        NSError *e = nil;
        MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
        d.vertexFunction = [lib newFunctionWithName:@"screen_vertex"];
        d.fragmentFunction = [lib newFunctionWithName:name];
        d.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA32Float;
        id<MTLRenderPipelineState> pipe = [dev newRenderPipelineStateWithDescriptor:d error:&e];
        if (!pipe) return fail(name, e), false;
        id<MTLTexture> color = target(dev, MTLPixelFormatRGBA32Float, kSide, kSide, MTLStorageModePrivate);
        id<MTLBuffer> back = [dev newBufferWithLength:kSide * kSide * 16 options:MTLResourceStorageModeShared];
        id<MTLCommandBuffer> cb = [queue commandBuffer];
        id<MTLRenderCommandEncoder> r = [cb renderCommandEncoderWithDescriptor:pass(color, nil)];
        const float t = 0;
        [r setRenderPipelineState:pipe];
        [r setVertexBytes:&t length:sizeof t atIndex:1];
        [r setFragmentTextures:textures withRange:NSMakeRange(0, kCount)];
        [r drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        [r endEncoding];
        id<MTLBlitCommandEncoder> b = [cb blitCommandEncoder];
        [b copyFromTexture:color sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                      sourceSize:MTLSizeMake(kSide, kSide, 1) toBuffer:back destinationOffset:0
          destinationBytesPerRow:kSide * 16 destinationBytesPerImage:kSide * kSide * 16];
        [b endEncoding];
        [cb commit];
        [cb waitUntilCompleted];
        if (cb.status != MTLCommandBufferStatusCompleted) return fail(name, cb.error), false;
        const float *px = back.contents;
        unsigned wrong = 0;
        for (unsigned i = 0; i < kSide * kSide; ++i) wrong += !(fabsf(px[i * 4] - (float)(i % kSide % kCount % 3)) < 0.02f);
        printf("%s a texture for each pixel, %s: %u of %d pixels wrong\n", wrong ? "FAIL" : "PASS",
               [name isEqual:@"level_fragment"] ? "its level" : "sampled", wrong, kSide * kSide);
        good &= !wrong;
    }
    return good;
}

int main(int argc, char **argv) {
    @autoreleasepool {
        const char *out = argc == 3 && !strcmp(argv[1], "--out") ? argv[2] : NULL;
        id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
        if (!dev) return fail(@"device", nil);
        printf("device: %s (%s)\n", dev.name.UTF8String, class_getName(object_getClass(dev)));
        NSError *e = nil;
        id<MTLLibrary> lib = [dev newLibraryWithSource:kSource options:nil error:&e];
        if (!lib) return fail(@"library", e);
        id<MTLRenderPipelineState> pipes[3];
        for (int i = 0; i < 3; ++i) {
            MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
            d.vertexFunction = [lib newFunctionWithName:@[ @"flat_vertex", @"cube_vertex", @"screen_vertex" ][i]];
            d.fragmentFunction = [lib newFunctionWithName:@[ @"color_fragment", @"lit_fragment", @"heavy_fragment" ][i]];
            d.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
            d.depthAttachmentPixelFormat = MTLPixelFormatDepth32Float;
            pipes[i] = [dev newRenderPipelineStateWithDescriptor:d error:&e];
            if (!pipes[i]) return fail(@"pipeline", e);
        }
        MTLDepthStencilDescriptor *dd = [MTLDepthStencilDescriptor new];
        dd.depthCompareFunction = MTLCompareFunctionLess;
        dd.depthWriteEnabled = YES;
        id<MTLDepthStencilState> depthState = [dev newDepthStencilStateWithDescriptor:dd];
        id<MTLCommandQueue> queue = [dev newCommandQueue];

        // A near green triangle, and a far red square behind it: the far one is drawn last
        enum { kSide = 256 };
        const simd_float4 at[9] = {{-0.5f, -0.5f, 0.2f, 1}, {0.5f, -0.5f, 0.2f, 1}, {-0.5f, 0.5f, 0.2f, 1},
                                   {-0.75f, -0.75f, 0.8f, 1}, {0.75f, -0.75f, 0.8f, 1}, {-0.75f, 0.75f, 0.8f, 1},
                                   {0.75f, -0.75f, 0.8f, 1}, {0.75f, 0.75f, 0.8f, 1}, {-0.75f, 0.75f, 0.8f, 1}};
        const simd_float4 colors[3] = {{0, 1, 0, 1}, {1, 0, 0, 1}, {1, 0, 0, 1}};
        id<MTLTexture> color = target(dev, MTLPixelFormatBGRA8Unorm, kSide, kSide, MTLStorageModePrivate);
        id<MTLTexture> depth = target(dev, MTLPixelFormatDepth32Float, kSide, kSide, MTLStorageModePrivate);
        id<MTLBuffer> back = [dev newBufferWithLength:kSide * kSide * 4 options:MTLResourceStorageModeShared];
        id<MTLCommandBuffer> cb = [queue commandBuffer];
        id<MTLRenderCommandEncoder> r = [cb renderCommandEncoderWithDescriptor:pass(color, depth)];
        [r setRenderPipelineState:pipes[0]];
        [r setDepthStencilState:depthState];
        [r setVertexBytes:at length:sizeof at atIndex:0];
        [r setVertexBytes:colors length:sizeof colors atIndex:1];
        [r drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:9];
        [r endEncoding];
        id<MTLBlitCommandEncoder> b = [cb blitCommandEncoder];
        [b copyFromTexture:color sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                      sourceSize:MTLSizeMake(kSide, kSide, 1) toBuffer:back destinationOffset:0
          destinationBytesPerRow:kSide * 4 destinationBytesPerImage:kSide * kSide * 4];
        [b endEncoding];
        [cb commit];
        [cb waitUntilCompleted];
        if (cb.status != MTLCommandBufferStatusCompleted) return fail(@"drawing", cb.error);
        const uint32_t *px = back.contents;
        unsigned green = 0, red = 0, blue = 0, other = 0;
        for (unsigned i = 0; i < kSide * kSide; ++i) {
            const uint32_t c = px[i];
            if (c == 0xff00ff00) ++green;
            else if (c == 0xffff0000) ++red;
            else if ((c & 0xffffff00) == 0xff000000 && ((c & 0xff) == 127 || (c & 0xff) == 128)) ++blue;
            else ++other;
        }
        if (out) {
            FILE *f = fopen(out, "wb");
            if (!f) return perror(out), 1;
            fprintf(f, "P6\n%d %d\n255\n", kSide, kSide);
            for (unsigned i = 0; i < kSide * kSide; ++i) fwrite((uint8_t[]){px[i] >> 16, px[i] >> 8, px[i]}, 1, 3, f);
            fclose(f);
        }
        // The square is 192 x 192 pixels, the triangle half of 128 x 128, give or take its diagonal
        const bool ok = !other && green >= 8064 && green <= 8320 && green + red == 192 * 192 && blue == kSide * kSide - 192 * 192;
        printf("%s scene: %u green, %u red, %u background, %u other pixels\n", ok ? "PASS" : "FAIL", green, red, blue, other);
        if (!ok) return 1;
        if (!pixel_textures(dev, lib, queue)) return 1;

        // Two loads at 1920x1080. The first: 20,000 turning boxes
        enum { kWidth = 1920, kHeight = 1080, kBoxes = 20000, kFrames = 120 };
        id<MTLTexture> big = target(dev, MTLPixelFormatBGRA8Unorm, kWidth, kHeight, MTLStorageModePrivate);
        id<MTLTexture> bigDepth = target(dev, MTLPixelFormatDepth32Float, kWidth, kHeight, MTLStorageModePrivate);
        const float n = 1, f = 200, s = 1.2f;
        const simd_float4x4 view = {{{s * kHeight / kWidth, 0, 0, 0}, {0, s, 0, 0}, {0, 0, f / (n - f), -1}, {0, 0, n * f / (n - f), 0}}};
        id<MTLBuffer> bigBack = [dev newBufferWithLength:kWidth * kHeight * 4 options:MTLResourceStorageModeShared];
        for (int load = 1; load <= 2; ++load) { // boxes, then a full screen of 2000 rounds a pixel
            const int frames = load == 1 ? kFrames : 60;
            double took = 0;
            for (int round = 0; round < 2; ++round) { // the first round compiles and fills caches
                const double t0 = [NSProcessInfo processInfo].systemUptime;
                id<MTLCommandBuffer> last = nil;
                for (int i = 0; i < frames; ++i) {
                    @autoreleasepool {
                        const float t = i * 0.02f;
                        last = [queue commandBuffer];
                        r = [last renderCommandEncoderWithDescriptor:pass(big, bigDepth)];
                        [r setRenderPipelineState:pipes[load]];
                        [r setDepthStencilState:depthState];
                        [r setVertexBytes:&view length:sizeof view atIndex:0];
                        [r setVertexBytes:&t length:sizeof t atIndex:1];
                        if (load == 1) [r drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:14 instanceCount:kBoxes];
                        else [r drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
                        [r endEncoding];
                        if (i == frames - 1) { // inside the time: the picture has to be there
                            b = [last blitCommandEncoder];
                            [b copyFromTexture:big sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                                          sourceSize:MTLSizeMake(kWidth, kHeight, 1) toBuffer:bigBack destinationOffset:0
                              destinationBytesPerRow:kWidth * 4 destinationBytesPerImage:kWidth * kHeight * 4];
                            [b endEncoding];
                        }
                        [last commit];
                    }
                }
                [last waitUntilCompleted];
                if (last.status != MTLCommandBufferStatusCompleted) return fail(@"the load", last.error);
                took = [NSProcessInfo processInfo].systemUptime - t0;
            }
            px = bigBack.contents;
            unsigned drawn = 0;
            for (unsigned i = 0; i < kWidth * kHeight; ++i) drawn += (px[i] & 0xffffff) != 0x7f && (px[i] & 0xffffff) != 0x80;
            printf("load: %d frames of %s at %dx%d in %.0f ms, %.0f frames a second; %u pixels drawn in the last\n", frames,
                   load == 1 ? "20000 boxes" : "a heavy shader", kWidth, kHeight, took * 1e3, frames / took, drawn);
            if (out && load == 1) {
                FILE *file = fopen([@(out) stringByAppendingString:@".load.ppm"].UTF8String, "wb");
                if (!file) return perror(out), 1;
                fprintf(file, "P6\n%d %d\n255\n", kWidth, kHeight);
                for (unsigned i = 0; i < kWidth * kHeight; ++i) fwrite((uint8_t[]){px[i] >> 16, px[i] >> 8, px[i]}, 1, 3, file);
                fclose(file);
            }
        }
    }
    return 0;
}
