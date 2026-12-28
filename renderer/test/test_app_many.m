// SPDX-License-Identifier: MIT
// Two hundred buffers in shared memory that nearly never change, as a game's meshes: the renderer has another thread look
// whether they did. Here a few do for each command buffer, by the CPU, a copy, a fill, a kernel or a texture over the same
// bytes, and every one that is read must have what was there when it was committed.
// clang -O2 -fobjc-arc -framework Metal -framework Foundation -framework CoreGraphics test_app_many.m -o test_app_many
// test_app_many [SEED]
#import <Metal/Metal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static NSString *const source =
    @"#include <metal_stdlib>\nusing namespace metal;\n"
     "kernel void sum(const device uint *b [[buffer(0)]], constant uint2 &n [[buffer(1)]], device uint *to [[buffer(2)]]) {"
     "  uint h = 0; for (uint i = 0; i < n.x; i++) h = h * 31 + b[i]; to[n.y] = h; }"
     "kernel void bump(device uint *b [[buffer(0)]], uint i [[thread_position_in_grid]]) { b[i] = b[i] * 5 + 3; }"
     "kernel void halves(texture2d<uint, access::write> a [[texture(0)]], texture2d<uint, access::write> b [[texture(1)]],"
     "  constant uint &from [[buffer(0)]], uint2 at [[thread_position_in_grid]]) {"
     "  uint v = from + at.y * a.get_width() + at.x; a.write(uint4(v), at); b.write(uint4(~v), at); }";
static uint32_t any(uint32_t n) { return (uint32_t)rand() % n; }
enum { BUFS = 200, ROUNDS = 250, FLIGHT = 3, LINES = 8, ROW = 1024 };
static uint32_t *want[BUFS], words[BUFS];
static uint32_t hash(int i) {
    uint32_t h = 0;
    for (uint32_t k = 0; k < words[i]; k++) h = h * 31 + want[i][k];
    return h;
}
int main(int argc, char **argv) {
    @autoreleasepool {
        const unsigned seed = argc > 1 ? (unsigned)atoi(argv[1]) : 1;
        srand(seed);
        NSError *e = nil;
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        id<MTLCommandQueue> q = [d newCommandQueue];
        id<MTLLibrary> l = [d newLibraryWithSource:source options:nil error:&e];
        printf("device: %s, seed %u\n", d.name.UTF8String, seed);
        if (!l) return printf("FAIL %s\n", e.description.UTF8String), 1;
        id<MTLComputePipelineState> sum = [d newComputePipelineStateWithFunction:[l newFunctionWithName:@"sum"] error:&e];
        id<MTLComputePipelineState> bump = [d newComputePipelineStateWithFunction:[l newFunctionWithName:@"bump"] error:&e];
        id<MTLComputePipelineState> halves = [d newComputePipelineStateWithFunction:[l newFunctionWithName:@"halves"] error:&e];
        static id<MTLBuffer> b[BUFS];
        id<MTLTexture> over[LINES], half[LINES][2]; /* of the first buffers' bytes, and of the first and the last half of them */
        for (int i = 0; i < BUFS; i++) {
            words[i] = i < LINES ? ROW * 4 : i % 40 == 9 ? 80000 : 64 + any(3000); /* some larger than 256 KB */
            want[i] = malloc(words[i] * 4);
            arc4random_buf(want[i], words[i] * 4);
            b[i] = [d newBufferWithBytes:want[i] length:words[i] * 4 options:0];
            if (i >= LINES) continue;
            MTLTextureDescriptor *t = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR32Uint width:ROW height:4 mipmapped:NO];
            t.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
            t.storageMode = b[i].storageMode;
            over[i] = [b[i] newTextureWithDescriptor:t offset:0 bytesPerRow:ROW * 4];
            t.usage = MTLTextureUsageShaderWrite, t.height = 2;
            for (uint32_t k = 0; k < 2; k++) half[i][k] = [b[i] newTextureWithDescriptor:t offset:k * 2 * ROW * 4 bytesPerRow:ROW * 4];
        }
        id<MTLBuffer> to[FLIGHT];
        id<MTLCommandBuffer> last[FLIGHT] = {nil};
        static uint32_t sums[FLIGHT][BUFS + 1][2]; /* which buffer, and its hash */
        uint32_t n[FLIGHT] = {0}, wrong = 0, reads = 0, changes[7] = {0};
        for (int f = 0; f < FLIGHT; f++) to[f] = [d newBufferWithLength:sizeof sums[0] options:0];
        for (int round = 0; round < ROUNDS + FLIGHT; round++) @autoreleasepool {
            const int f = round % FLIGHT, alone = any(3) == 0;
            /* the CPU may write only what no command buffer on its way uses: those here are done, or it waits for all */
            for (int k = 0; k < FLIGHT; k++) {
                const int g = (round + k) % FLIGHT;
                if (!last[g] || (k && !alone)) continue;
                [last[g] waitUntilCompleted];
                for (uint32_t i = 0; i < n[g]; i++)
                    if (((uint32_t *)to[g].contents)[i] != sums[g][i][1] && wrong++ < 5) printf("  round %d: buffer %u has other bytes\n", round, sums[g][i][0]);
                last[g] = nil;
            }
            if (round >= ROUNDS) continue;
            if (alone)
                for (uint32_t k = any(4); k; k--) {
                    const uint32_t i = any(BUFS), w = any(words[i]);
                    want[i][w] ^= 1u << any(32);
                    ((uint32_t *)b[i].contents)[w] = want[i][w];
                    changes[0]++;
                }
            if (any(40) == 0) { /* another in its place */
                const uint32_t i = LINES + any(BUFS - LINES);
                want[i][0]++;
                b[i] = [d newBufferWithBytes:want[i] length:words[i] * 4 options:0];
                changes[1]++;
            }
            id<MTLCommandBuffer> c = [q commandBuffer];
            n[f] = 0;
            for (uint32_t part = 1 + any(3); part; part--) {
                id<MTLComputeCommandEncoder> en = [c computeCommandEncoder];
                for (uint32_t i = 0; i < BUFS && n[f] <= BUFS; i++) {
                    if (part > 1 && any(8)) continue; /* the last part reads nearly all, the others a few */
                    if (part == 1 && any(16) == 0) continue;
                    const uint32_t at[2] = {words[i], n[f]};
                    [en setComputePipelineState:sum];
                    [en setBuffer:b[i] offset:0 atIndex:0];
                    [en setBytes:at length:8 atIndex:1];
                    [en setBuffer:to[f] offset:0 atIndex:2];
                    [en dispatchThreadgroups:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
                    sums[f][n[f]][0] = i, sums[f][n[f]++][1] = hash((int)i), reads++;
                    if (any(200) == 0) {
                        [en setComputePipelineState:bump];
                        [en dispatchThreads:MTLSizeMake(words[i], 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
                        for (uint32_t k = 0; k < words[i]; k++) want[i][k] = want[i][k] * 5 + 3;
                        changes[2]++;
                    }
                }
                [en endEncoding];
                if (any(2)) continue;
                const uint32_t i = any(BUFS), s = any(BUFS), byte = any(256);
                id<MTLBlitCommandEncoder> bl = [c blitCommandEncoder];
                if (any(2)) {
                    const uint32_t k = MIN(words[i], words[s]) / 2;
                    if (i != s) {
                        [bl copyFromBuffer:b[s] sourceOffset:0 toBuffer:b[i] destinationOffset:4 * k size:4 * k];
                        memcpy(want[i] + k, want[s], 4 * k), changes[3]++;
                    }
                } else {
                    [bl fillBuffer:b[i] range:NSMakeRange(8, 32) value:(uint8_t)byte];
                    memset(want[i] + 2, (int)byte, 32), changes[4]++;
                }
                [bl endEncoding];
                const uint32_t t = any(2) ? 0 : any(LINES); /* the first often more than once in a command buffer */
                MTLRenderPassDescriptor *r = [MTLRenderPassDescriptor renderPassDescriptor];
                r.colorAttachments[0].texture = over[t];
                r.colorAttachments[0].loadAction = MTLLoadActionClear;
                r.colorAttachments[0].clearColor = MTLClearColorMake(byte, 0, 0, 0);
                [[c renderCommandEncoderWithDescriptor:r] endEncoding];
                for (uint32_t k = 0; k < words[t]; k++) want[t][k] = byte;
                changes[5]++;
                const uint32_t w = any(2) ? 0 : any(LINES), from = (uint32_t)rand();
                id<MTLComputeCommandEncoder> two = [c computeCommandEncoder]; /* one command writes both */
                [two setComputePipelineState:halves];
                [two setTexture:half[w][0] atIndex:0];
                [two setTexture:half[w][1] atIndex:1];
                [two setBytes:&from length:4 atIndex:0];
                [two dispatchThreads:MTLSizeMake(ROW, 2, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
                [two endEncoding];
                for (uint32_t k = 0; k < 2 * ROW; k++) want[w][k] = from + k, want[w][2 * ROW + k] = ~(from + k);
                changes[6]++;
            }
            [c commit];
            last[f] = c;
        }
        printf("%s %u reads of %d buffers, changed %u times by the CPU, %u replaced, %u by a kernel, %u copies, %u fills, %u passes, %u pairs of textures: %u wrong\n",
               wrong ? "FAIL" : "PASS", reads, BUFS, changes[0], changes[1], changes[2], changes[3], changes[4], changes[5], changes[6], wrong);
        for (int i = 0; i < BUFS; i++) wrong += memcmp(b[i].contents, want[i], words[i] * 4) != 0;
        printf("%s ... and the CPU finds them all as they should be\n", wrong ? "FAIL" : "PASS");
        return !!wrong;
    }
}
