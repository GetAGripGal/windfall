// SPDX-License-Identifier: MIT
// Textures that a kernel finds by their gpuResourceID in memory, while the app makes and lets go of very many objects, as a
// game does in an hour. The renderer finds textures in a table by ID; a larger table that it could not fill sent the card to
// garbage addresses, which hung it. So on a graphics card, never run this with a renderer without that fix, except with "dry".
// clang -O2 -fobjc-arc -framework Metal -framework Foundation -framework CoreGraphics test_app_names.m -o test_app_names
// test_app_names [OBJECTS [keep|free [dry]]]
//   OBJECTS  made between the first and the last command buffer, 1200000 if not given: a table of at least 37 MB
//   keep     they stay, so that no ID can be used again and the table has to grow; free (the default): each goes at once
//   dry      the kernel is bound in the same way but reads no texture: safe, and the renderer's log tells whether there was
//            room for the table ("out of VRAM for ...")
// To have no room for it, start the renderer with little host memory: AC_WINDFALL_GTT_MB=32 ./windfall-mac draw ...
#import <Metal/Metal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { LIVE = 32, SIDE = 16, ROUNDS = 120, FLIGHT = 3 };
static NSString *const source =
    @"#include <metal_stdlib>\nusing namespace metal;\n"
     "struct many { array<texture2d<uint>, 32> t; };\n"
     "kernel void look(const device many &a [[buffer(0)]], device uint *to [[buffer(1)]], constant uint &n [[buffer(2)]],"
     "  uint i [[thread_position_in_grid]]) {"
     "  uint h = 7; if (i < n) for (uint y = 0; y < 16; y++) for (uint x = 0; x < 16; x++) h = h * 31 + a.t[i].read(uint2(x, y)).x;"
     "  to[i] = h; }";
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
static uint32_t next = 1;
static id<MTLTexture> make(id<MTLDevice> d, uint32_t *hash) { /* one with texels that no other has */
    MTLTextureDescriptor *t = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR32Uint width:SIDE height:SIDE mipmapped:NO];
    t.usage = MTLTextureUsageShaderRead;
    t.storageMode = d.hasUnifiedMemory ? MTLStorageModeShared : MTLStorageModeManaged;
    id<MTLTexture> x = [d newTextureWithDescriptor:t];
    uint32_t p[SIDE * SIDE];
    *hash = 7;
    for (int i = 0; i < SIDE * SIDE; i++) p[i] = next++ * 2654435761u, *hash = *hash * 31 + p[i];
    [x replaceRegion:MTLRegionMake2D(0, 0, SIDE, SIDE) mipmapLevel:0 withBytes:p bytesPerRow:SIDE * 4];
    return x;
}
int main(int argc, char **argv) {
    @autoreleasepool {
        const long objects = argc > 1 ? atol(argv[1]) : 1200000;
        const BOOL keep = argc > 2 && !strcmp(argv[2], "keep"), dry = argc > 3 && !strcmp(argv[3], "dry");
        NSError *e = nil;
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        printf("device: %s, %ld objects%s%s\n", d.name.UTF8String, objects, keep ? ", kept" : "", dry ? ", dry" : "");
        id<MTLCommandQueue> q = [d newCommandQueue];
        id<MTLLibrary> l = [d newLibraryWithSource:source options:nil error:&e];
        id<MTLComputePipelineState> look = l ? [d newComputePipelineStateWithFunction:[l newFunctionWithName:@"look"] error:&e] : nil;
        if (!look) return printf("FAIL %s\n", e.description.UTF8String), 1;
        static id<MTLTexture> t[LIVE];
        static uint32_t is[LIVE], want[FLIGHT][LIVE];
        id<MTLBuffer> names[FLIGHT], to[FLIGHT];
        id<MTLCommandBuffer> last[FLIGHT] = {nil};
        NSArray *used[FLIGHT] = {nil}; /* what a command buffer reads stays until it is done */
        NSMutableArray *kept = [NSMutableArray array];
        for (int i = 0; i < LIVE; i++) t[i] = make(d, &is[i]);
        for (int f = 0; f < FLIGHT; f++) {
            names[f] = [d newBufferWithLength:LIVE * sizeof(MTLResourceID) options:0];
            to[f] = [d newBufferWithLength:LIVE * 4 options:0];
        }
        unsigned wrong = 0, errors = 0, reads = 0;
        long made = 0;
        double longest = 0;
        const double start = now();
        for (int r = 0; r < ROUNDS + FLIGHT; r++) @autoreleasepool {
            const int f = r % FLIGHT;
            if (last[f]) {
                [last[f] waitUntilCompleted];
                if (last[f].status != MTLCommandBufferStatusCompleted && !errors++) printf("error: %s\n", last[f].error.description.UTF8String);
                for (int i = 0; i < LIVE; i++, reads++)
                    if (((uint32_t *)to[f].contents)[i] != want[f][i] && wrong++ < 4) printf("round %d, texture %d: not its texels\n", r - FLIGHT, i);
                last[f] = nil, used[f] = nil;
            }
            if (r >= ROUNDS || errors) continue; /* after an error the card may be gone: only collect the others */
            const long until = objects * (r + 1) / ROUNDS;
            while (made < until) @autoreleasepool {
                for (int k = 0; k < 256 && made < until; k++, made++) {
                    id<MTLBuffer> b = [d newBufferWithLength:16 options:0];
                    if (!b) return printf("FAIL no buffer after %ld\n", made), 1;
                    if (keep) [kept addObject:b];
                }
            }
            t[r % LIVE] = make(d, &is[r % LIVE]); /* the newest ID: where the table grows, it is in the new part */
            for (int i = 0; i < LIVE; i++) ((MTLResourceID *)names[f].contents)[i] = t[i].gpuResourceID, want[f][i] = dry ? 7 : is[i];
            memset(to[f].contents, 0xee, LIVE * 4);
            used[f] = [NSArray arrayWithObjects:t count:LIVE];
            const double at = now();
            last[f] = [q commandBuffer];
            id<MTLComputeCommandEncoder> c = [last[f] computeCommandEncoder];
            [c setComputePipelineState:look];
            [c setBuffer:names[f] offset:0 atIndex:0];
            [c setBuffer:to[f] offset:0 atIndex:1];
            const uint32_t n = dry ? 0 : LIVE;
            [c setBytes:&n length:4 atIndex:2];
            [c useResources:t count:LIVE usage:MTLResourceUsageRead];
            [c dispatchThreads:MTLSizeMake(LIVE, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
            [c endEncoding];
            [last[f] commit];
            if (now() - at > longest) longest = now() - at;
        }
        printf("%ld objects, %u textures read, %.1f s, longest commit %.1f ms\n", made, reads, now() - start, longest * 1e3);
        const BOOL ok = !wrong && !errors && made == objects && reads == ROUNDS * LIVE;
        printf("%s %u wrong, %u errors\n", ok ? "PASS" : "FAIL", wrong, errors);
        return !ok;
    }
}
