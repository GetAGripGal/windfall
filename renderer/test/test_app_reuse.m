// SPDX-License-Identifier: MIT
// Pipelines that an app drops and makes again, alike but for one thing, and MoltenVK's loop that copies bytes: the renderer
// keeps the first for when the same is asked for, and does the second as a copy.
// clang -O2 -fobjc-arc -framework Metal -framework Foundation -framework CoreGraphics test_app_reuse.m -o test_app_reuse
#import <Metal/Metal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static NSString *const source =
    @"#include <metal_stdlib>\nusing namespace metal;\n"
     "constant float shade [[function_constant(0)]];"
     "vertex float4 corner(uint i [[vertex_id]], const device float *at [[buffer(0)]]) { return float4(i & 1 ? 3 : -1, i & 2 ? 3 : -1, 0, 1) + at[0] * 0; }"
     "struct In { float2 at [[attribute(0)]]; };"
     "vertex float4 fetched(In in [[stage_in]]) { return float4(in.at, 0, 1); }"
     "fragment float4 flat() { return float4(shade, 0.25, 0.5, 0.5); }"
     "typedef struct { uint32_t srcOffset; uint32_t dstOffset; uint32_t size; } CopyInfo;"
     "kernel void cmdCopyBufferBytes(device uint8_t* src [[ buffer(0) ]], device uint8_t* dst [[ buffer(1) ]],"
     " constant CopyInfo& info [[ buffer(2) ]]) { for (size_t i = 0; i < info.size; i++) dst[i + info.dstOffset] = src[i + info.srcOffset]; }"
     "kernel void bump(device uchar *b [[buffer(0)]], uint i [[thread_position_in_grid]]) { b[i] = b[i] * 5 + 3; }";
static id<MTLDevice> d;
static id<MTLCommandQueue> q;
static id<MTLLibrary> l;
static int failed;
static void say(int ok, const char *what) { failed += !ok; printf("%s %s\n", ok ? "PASS" : "FAIL", what); }

struct kind { const char *name; float shade; int blend, mask, stride; uint32_t want; }; /* want: BGRA8, from (0, 0, 0, 0) */
static id<MTLRenderPipelineState> made(const struct kind *k) {
    NSError *e = nil;
    MTLFunctionConstantValues *v = [MTLFunctionConstantValues new];
    [v setConstantValue:&k->shade type:MTLDataTypeFloat atIndex:0];
    MTLRenderPipelineDescriptor *p = [MTLRenderPipelineDescriptor new];
    p.vertexFunction = [l newFunctionWithName:@"fetched"];
    p.fragmentFunction = [l newFunctionWithName:@"flat" constantValues:v error:&e];
    MTLVertexDescriptor *vd = [MTLVertexDescriptor vertexDescriptor];
    vd.attributes[0].format = MTLVertexFormatFloat2;
    vd.attributes[0].bufferIndex = 0;
    vd.layouts[0].stride = (NSUInteger)k->stride;
    p.vertexDescriptor = vd;
    p.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
    p.colorAttachments[0].writeMask = (MTLColorWriteMask)k->mask;
    p.colorAttachments[0].blendingEnabled = k->blend;
    p.colorAttachments[0].sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
    p.colorAttachments[0].sourceAlphaBlendFactor = MTLBlendFactorOne;
    id<MTLRenderPipelineState> s = [d newRenderPipelineStateWithDescriptor:p error:&e];
    if (!s) printf("%s: %s\n", k->name, e.description.UTF8String);
    return s;
}
static uint32_t drawn(id<MTLRenderPipelineState> p) {
    MTLTextureDescriptor *t = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:16 height:16 mipmapped:NO];
    t.usage = MTLTextureUsageRenderTarget;
    t.storageMode = MTLStorageModeShared;
    id<MTLTexture> to = [d newTextureWithDescriptor:t];
    /* a triangle over all of it with 8 bytes from one corner to the next, and one over a quarter with 16 */
    const float at[12] = {-1, -1, 3, -1, -1, 3, 0, 0, -1, 0, 0, 0};
    MTLRenderPassDescriptor *r = [MTLRenderPassDescriptor renderPassDescriptor];
    r.colorAttachments[0].texture = to;
    r.colorAttachments[0].loadAction = MTLLoadActionClear;
    id<MTLCommandBuffer> c = [q commandBuffer];
    id<MTLRenderCommandEncoder> e = [c renderCommandEncoderWithDescriptor:r];
    [e setRenderPipelineState:p];
    [e setVertexBytes:at length:sizeof at atIndex:0];
    [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [e endEncoding];
    [c commit];
    [c waitUntilCompleted];
    uint32_t texel = 0;
    [to getBytes:&texel bytesPerRow:64 fromRegion:MTLRegionMake2D(13, 3, 1, 1) mipmapLevel:0];
    return texel;
}
static void pipelines(void) {
    const int all = MTLColorWriteMaskAll;
    static struct kind k[5];
    k[0] = (struct kind){"plain", 1, 0, all, 8, 0};
    k[1] = (struct kind){"another constant", 0.5f, 0, all, 8, 0};
    k[2] = (struct kind){"blended", 1, 1, all, 8, 0};
    k[3] = (struct kind){"without green", 1, 0, all & ~MTLColorWriteMaskGreen, 8, 0};
    k[4] = (struct kind){"another stride", 1, 0, all, 16, 0};
    int wrong = 0, alike = 0, rounds = 0;
    for (int i = 0; i < 5; i++) @autoreleasepool { k[i].want = drawn(made(&k[i])); }
    for (int i = 0; i < 5; i++) for (int j = 0; j < i; j++) alike += k[i].want == k[j].want;
    say(!alike, "five pipelines, alike but for one thing, draw differently");
    for (; rounds < 60; rounds++) @autoreleasepool {
        const int i = (int)arc4random_uniform(5), j = (int)arc4random_uniform(5);
        id<MTLRenderPipelineState> a = made(&k[i]), b = made(&k[j]), again = made(&k[i]); /* two alike at once, too */
        wrong += drawn(b) != k[j].want;
        wrong += drawn(a) != k[i].want;
        b = nil;
        wrong += drawn(again) != k[i].want;
    }
    printf("%s ... and the same when made again: %d of %d wrong\n", wrong ? "FAIL" : "PASS", wrong, 3 * rounds);
    failed += !!wrong;
    NSMutableArray *many = [NSMutableArray new];
    for (int i = 0; i < 1100; i++) { /* more than the renderer keeps */
        struct kind one = k[0];
        one.shade = (float)i / 1100;
        id<MTLRenderPipelineState> s = made(&one);
        if (s) [many addObject:s];
    }
    const NSUInteger n = many.count;
    [many removeAllObjects];
    say(n == 1100 && drawn(made(&k[0])) == k[0].want && drawn(made(&k[2])) == k[2].want, "... and after 1100 more came and went");
}

enum { SIZE = 300000 };
static void copies(void) {
    NSError *e = nil;
    id<MTLComputePipelineState> loop = [d newComputePipelineStateWithFunction:[l newFunctionWithName:@"cmdCopyBufferBytes"] error:&e];
    id<MTLComputePipelineState> bump = [d newComputePipelineStateWithFunction:[l newFunctionWithName:@"bump"] error:&e];
    static uint8_t want[2][SIZE];
    id<MTLBuffer> b[2], back = [d newBufferWithLength:SIZE options:0];
    int wrong[2] = {0}, times[2] = {0};
    for (int way = 0; way < 2; way++) {
        b[0] = [d newBufferWithLength:SIZE options:0];
        b[1] = [d newBufferWithLength:SIZE options:way ? MTLResourceStorageModePrivate : 0];
        arc4random_buf(want[0], SIZE);
        memcpy(b[0].contents, want[0], SIZE);
        memset(want[1], 0, SIZE);
        id<MTLCommandBuffer> c = [q commandBuffer];
        id<MTLBlitCommandEncoder> bl = [c blitCommandEncoder];
        [bl fillBuffer:b[1] range:NSMakeRange(0, SIZE) value:0];
        [bl endEncoding];
        [c commit];
        for (int i = 0; i < 150; i++) @autoreleasepool {
            [c waitUntilCompleted];
            if (i % 3 == 0) { /* the CPU changes the source */
                const size_t at = arc4random_uniform(SIZE);
                want[0][at] ^= 0x55;
                ((uint8_t *)b[0].contents)[at] ^= 0x55;
            }
            c = [q commandBuffer];
            id<MTLComputeCommandEncoder> en = [c computeCommandEncoder];
            for (int k = 0; k < 4; k++) {
                const int from = arc4random_uniform(4) == 0, to = arc4random_uniform(4) != 0;
                if (arc4random_uniform(4) == 0) { /* the card changes it */
                    const uint32_t n = 1 + arc4random_uniform(5000);
                    [en setComputePipelineState:bump];
                    [en setBuffer:b[from] offset:0 atIndex:0];
                    [en dispatchThreads:MTLSizeMake(n, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
                    for (uint32_t x = 0; x < n; x++) want[from][x] = (uint8_t)(want[from][x] * 5 + 3);
                }
                const uint32_t n = arc4random_uniform(k ? 40 : 9000), off = 4 * arc4random_uniform(8);
                uint32_t info[3] = {arc4random_uniform(SIZE - 9100), arc4random_uniform(SIZE - 9100), n};
                /* within one buffer, next to each other or anywhere: never overlapping, which Metal doesn't allow */
                if (from == to && k == 1) info[1] = info[0] + n + arc4random_uniform(6);
                while (from == to && info[0] < info[1] + n && info[1] < info[0] + n) info[1] = arc4random_uniform(SIZE - 9100);
                [en setComputePipelineState:loop];
                [en setBuffer:b[from] offset:off atIndex:0];
                [en setBuffer:b[to] offset:off atIndex:1];
                [en setBytes:info length:sizeof info atIndex:2];
                [en dispatchThreadgroups:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
                for (uint32_t x = 0; x < n; x++) want[to][off + info[1] + x] = want[from][off + info[0] + x];
                times[way]++;
            }
            [en endEncoding];
            id<MTLBlitCommandEncoder> out = [c blitCommandEncoder];
            [out copyFromBuffer:b[1] sourceOffset:0 toBuffer:back destinationOffset:0 size:SIZE];
            [out endEncoding];
            [c commit];
            [c waitUntilCompleted];
            if (memcmp(back.contents, want[1], SIZE) || memcmp(b[0].contents, want[0], SIZE)) {
                wrong[way]++;
                memcpy(want[1], back.contents, SIZE);
                memcpy(want[0], b[0].contents, SIZE);
            }
        }
        printf("%s bytes copied by MoltenVK's loop, %s: %d of 150 rounds wrong, %d copies\n", wrong[way] ? "FAIL" : "PASS",
               way ? "to and from a private buffer" : "between shared buffers", wrong[way], times[way]);
        failed += !!wrong[way];
    }
}
int main(void) {
    @autoreleasepool {
        NSError *e = nil;
        d = MTLCreateSystemDefaultDevice();
        q = [d newCommandQueue];
        l = [d newLibraryWithSource:source options:nil error:&e];
        printf("device: %s\n", d.name.UTF8String);
        if (!l) return printf("FAIL %s\n", e.description.UTF8String), 1;
        pipelines();
        copies();
        return !!failed;
    }
}
