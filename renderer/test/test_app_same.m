// SPDX-License-Identifier: MIT
// Draws whose fragment stage has mostly what the last draw's had, and sometimes one thing else: the renderer leaves it bound
// for as long as nothing changes. Each draw fills one cell of 16 x 16 with five values that the test knows.
// clang -O2 -fobjc-arc -framework Metal -framework Foundation -framework CoreGraphics test_app_same.m -o test_app_same
// test_app_same [SEED]
#import <Metal/Metal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static NSString *const source =
    @"#include <metal_stdlib>\nusing namespace metal;\n"
     "struct Set { texture2d<float> t [[id(0)]]; constant uint *v [[id(1)]]; };"
     "struct Out { float4 at [[position]]; };"
     "vertex Out cell(uint i [[vertex_id]], constant uint &n [[buffer(0)]]) {"
     "  float2 c = float2(n % 16 + (i & 1), n / 16 + (i >> 1)) / 8 - 1; return {float4(c.x, -c.y, 0, 1)}; }"
     "static float4 color(texture2d<float> t, sampler s, constant uint &v, const device uint *b, constant Set &a) {"
     /* the texture has two texels: a sampler that clamps finds the right one at 1.25, one that repeats the left one */
     "  return float4(t.sample(s, float2(1.25, 0.5)).r, (v & 15) / 255.0 + (b[0] & 15) * 16 / 255.0, (a.v[0] & 255) / 255.0, a.t.read(uint2(0)).r); }"
     "fragment float4 plain(Out in [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]],"
     "  constant uint &v [[buffer(1)]], const device uint *b [[buffer(2)]], constant Set &a [[buffer(3)]]) { return color(t, s, v, b, a); }"
     "fragment float4 counted(Out in [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]],"
     "  constant uint &v [[buffer(1)]], const device uint *b [[buffer(2)]], constant Set &a [[buffer(3)]],"
     "  device atomic_uint *n [[buffer(4)]]) { atomic_fetch_add_explicit(n, 1, memory_order_relaxed); return color(t, s, v, b, a); }";
static id<MTLDevice> d;
static uint32_t any(uint32_t n) { return (uint32_t)rand() % n; }

enum { TEXS = 6, BUFS = 4, SETS = 3, CELLS = 256, W = 128 };
static id<MTLTexture> tex[TEXS];
static uint8_t texel[TEXS][2];
static id<MTLBuffer> buf[BUFS], sets;
static uint32_t value[BUFS][65]; /* at 0 and 256 bytes */
static int set_tex[SETS], set_buf[SETS];
static NSUInteger stride;
static id<MTLArgumentEncoder> enc;

static void new_texture(int i, id<MTLBlitCommandEncoder> with) {
    if (!with || !tex[i]) {
        MTLTextureDescriptor *t = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR8Unorm width:2 height:1 mipmapped:NO];
        t.usage = MTLTextureUsageShaderRead;
        t.storageMode = MTLStorageModeShared;
        tex[i] = [d newTextureWithDescriptor:t];
    }
    for (int k = 0; k < 2; k++) texel[i][k] = (uint8_t)any(256);
    if (!with) {
        [tex[i] replaceRegion:MTLRegionMake2D(0, 0, 2, 1) mipmapLevel:0 withBytes:texel[i] bytesPerRow:2];
        return;
    }
    id<MTLBuffer> from = [d newBufferWithBytes:texel[i] length:2 options:0];
    [with copyFromBuffer:from sourceOffset:0 sourceBytesPerRow:2 sourceBytesPerImage:2 sourceSize:MTLSizeMake(2, 1, 1)
               toTexture:tex[i] destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
}
static void fill_set(int i) {
    set_tex[i] = (int)any(TEXS), set_buf[i] = (int)any(BUFS);
    [enc setArgumentBuffer:sets offset:(NSUInteger)i * stride];
    [enc setTexture:tex[set_tex[i]] atIndex:0];
    [enc setBuffer:buf[set_buf[i]] offset:0 atIndex:1];
}
static struct { int tex, clamps, buf, far, set, pipe; uint32_t v; } now;
static uint32_t want_now(void) { /* BGRA8 */
    const uint32_t r = texel[now.tex][now.clamps], g = (now.v & 15) + (value[now.buf][now.far * 64] & 15) * 16;
    const uint32_t b = value[set_buf[now.set]][0] & 255, a = texel[set_tex[now.set]][0];
    return a << 24 | r << 16 | g << 8 | b;
}
int main(int argc, char **argv) {
    @autoreleasepool {
        const unsigned seed = argc > 1 ? (unsigned)atoi(argv[1]) : 1;
        srand(seed);
        NSError *e = nil;
        d = MTLCreateSystemDefaultDevice();
        id<MTLCommandQueue> q = [d newCommandQueue];
        id<MTLLibrary> l = [d newLibraryWithSource:source options:nil error:&e];
        printf("device: %s, seed %u\n", d.name.UTF8String, seed);
        if (!l) return printf("FAIL %s\n", e.description.UTF8String), 1;
        id<MTLRenderPipelineState> pipe[3];
        for (int i = 0; i < 3; i++) { /* two that differ in the vertex stage's neighbors only, and one that writes */
            MTLRenderPipelineDescriptor *p = [MTLRenderPipelineDescriptor new];
            p.vertexFunction = [l newFunctionWithName:@"cell"];
            p.fragmentFunction = [l newFunctionWithName:i == 2 ? @"counted" : @"plain"];
            p.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
            p.colorAttachments[0].blendingEnabled = i == 1; /* adds to a cleared cell */
            p.colorAttachments[0].destinationRGBBlendFactor = p.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorOne;
            if (!(pipe[i] = [d newRenderPipelineStateWithDescriptor:p error:&e])) return printf("FAIL %s\n", e.description.UTF8String), 1;
        }
        id<MTLSamplerState> smp[2];
        for (int i = 0; i < 2; i++) {
            MTLSamplerDescriptor *s = [MTLSamplerDescriptor new];
            s.sAddressMode = i ? MTLSamplerAddressModeClampToEdge : MTLSamplerAddressModeRepeat;
            smp[i] = [d newSamplerStateWithDescriptor:s];
        }
        for (int i = 0; i < TEXS; i++) new_texture(i, nil);
        for (int i = 0; i < BUFS; i++) {
            buf[i] = [d newBufferWithLength:sizeof value[i] options:0];
            for (int k = 0; k < 65; k++) value[i][k] = any(256);
            memcpy(buf[i].contents, value[i], sizeof value[i]);
        }
        enc = [[l newFunctionWithName:@"plain"] newArgumentEncoderWithBufferIndex:3];
        stride = (enc.encodedLength + 255) & ~(NSUInteger)255;
        sets = [d newBufferWithLength:SETS * stride options:0];
        for (int i = 0; i < SETS; i++) fill_set(i);
        id<MTLBuffer> count = [d newBufferWithLength:4 options:0];
        MTLTextureDescriptor *t = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:W height:W mipmapped:NO];
        t.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
        t.storageMode = MTLStorageModeShared;
        id<MTLTexture> to[2] = {[d newTextureWithDescriptor:t], [d newTextureWithDescriptor:t]};
        static uint32_t want[2][CELLS], got[W * W];
        uint32_t wrong = 0, draws = 0, alike = 0, counted = 0, rounds = 0;
        for (; rounds < 150; rounds++) @autoreleasepool {
            /* what the CPU changes between command buffers, mostly under the same bindings */
            if (any(3) == 0) new_texture((int)any(TEXS), nil);
            if (any(3) == 0) {
                const uint32_t i = any(BUFS), k = any(2) * 64;
                value[i][k] = any(256);
                ((uint32_t *)buf[i].contents)[k] = value[i][k];
            }
            for (int i = 0; i < SETS; i++) fill_set(i); /* (their textures may be others) */
            id<MTLCommandBuffer> c = [q commandBuffer];
            memset(want, 0, sizeof want);
            uint32_t cell[2] = {0};
            for (uint32_t passes = 2 + any(4), pass = 0; pass < passes; pass++) {
                const uint32_t w = pass & 1;
                MTLRenderPassDescriptor *r = [MTLRenderPassDescriptor renderPassDescriptor];
                r.colorAttachments[0].texture = to[w];
                r.colorAttachments[0].loadAction = pass < 2 ? MTLLoadActionClear : MTLLoadActionLoad;
                r.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 0);
                id<MTLRenderCommandEncoder> en = [c renderCommandEncoderWithDescriptor:r];
                int whole = 1; /* an encoder starts with nothing bound */
                for (uint32_t n = 1 + any(50); n && cell[w] < CELLS; n--) {
                    const uint32_t what = whole ? 99 : any(24);
                    if (whole || what == 0) now.tex = (int)any(TEXS), [en setFragmentTexture:tex[now.tex] atIndex:0];
                    if (whole || what == 1) now.clamps = (int)any(2), [en setFragmentSamplerState:smp[now.clamps] atIndex:0];
                    if (whole || what == 2) now.v = any(16), [en setFragmentBytes:&now.v length:4 atIndex:1];
                    if (whole || what == 3) now.buf = (int)any(BUFS), now.far = (int)any(2), [en setFragmentBuffer:buf[now.buf] offset:(NSUInteger)now.far * 256 atIndex:2];
                    if (whole || what == 4) now.far = (int)any(2), [en setFragmentBufferOffset:(NSUInteger)now.far * 256 atIndex:2];
                    if (whole || what == 5) now.set = (int)any(SETS), [en setFragmentBuffer:sets offset:(NSUInteger)now.set * stride atIndex:3];
                    if (whole || what == 6) now.pipe = (int)any(3), [en setRenderPipelineState:pipe[now.pipe]];
                    if (whole) [en setFragmentBuffer:count offset:0 atIndex:4];
                    if (whole || what == 7 || what == 5) {
                        [en useResource:tex[set_tex[now.set]] usage:MTLResourceUsageRead stages:MTLRenderStageFragment];
                        [en useResource:buf[set_buf[now.set]] usage:MTLResourceUsageRead stages:MTLRenderStageFragment];
                    }
                    if (what == 8) [en setScissorRect:(MTLScissorRect){0, 0, W, W}];
                    alike += what > 7;
                    whole = 0;
                    const uint32_t at = cell[w]++;
                    [en setVertexBytes:&at length:4 atIndex:0];
                    [en drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
                    want[w][at] = want_now();
                    draws++, counted += now.pipe == 2;
                }
                [en endEncoding];
                if (any(2)) { /* the card changes what the next pass finds under the same names */
                    id<MTLBlitCommandEncoder> b = [c blitCommandEncoder];
                    new_texture(now.tex, b);
                    const uint32_t byte = any(256);
                    [b fillBuffer:buf[now.buf] range:NSMakeRange(0, sizeof value[0]) value:(uint8_t)byte];
                    for (int k = 0; k < 65; k++) value[now.buf][k] = byte * 0x01010101u;
                    [b endEncoding];
                }
            }
            [c commit];
            [c waitUntilCompleted];
            for (int w = 0; w < 2; w++) {
                [to[w] getBytes:got bytesPerRow:W * 4 fromRegion:MTLRegionMake2D(0, 0, W, W) mipmapLevel:0];
                for (uint32_t i = 0; i < CELLS; i++) {
                    const uint32_t g = got[(i / 16 * 8 + 4) * W + i % 16 * 8 + 4];
                    int far = 0;
                    for (int k = 0; k < 4; k++) far |= abs((int)(g >> 8 * k & 255) - (int)(want[w][i] >> 8 * k & 255)) > 1;
                    if (far && wrong++ < 5) printf("  round %u, target %d, cell %u: %08x, not %08x\n", rounds, w, i, g, want[w][i]);
                }
            }
        }
        const uint32_t n = *(uint32_t *)count.contents;
        printf("%s %u draws, %u of them like the last: %u cells wrong\n", wrong ? "FAIL" : "PASS", draws, alike, wrong);
        printf("%s %u pixels counted by the draws that write, of %u\n", n == counted * 64 ? "PASS" : "FAIL", n, counted * 64);
        return wrong || n != counted * 64;
    }
}
