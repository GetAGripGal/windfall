// SPDX-License-Identifier: MIT
// Numbered pictures drawn into three IOSurfaces and a buffer's texture, with the next command buffer committed at once: the
// renderer may still be bringing back the last one's. Whoever hears that a command buffer is done (its handler, a shared
// event's listener, a wait) must find its picture there, or a newer one, never an older; handlers come in order; and what a
// later command buffer of this or another queue reads is exactly what the ones before it drew.
// clang -O2 -fobjc-arc -framework Metal -framework Foundation -framework IOSurface -framework CoreGraphics test_app_frames.m -o test_app_frames
// test_app_frames [SEED [quit]]    quit: ends with command buffers on their way
#import <IOSurface/IOSurface.h>
#import <Metal/Metal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static NSString *const source =
    @"#include <metal_stdlib>\nusing namespace metal;\n"
     "kernel void work(device uint *b [[buffer(0)]], constant uint &n [[buffer(1)]], uint i [[thread_position_in_grid]]) {"
     "  uint h = b[i]; for (uint k = 0; k < n; k++) h = h * 1664525 + k; b[i] = h; }"
     "kernel void look(texture2d<float, access::read> t [[texture(0)]], device uint2 *to [[buffer(0)]], constant uint &at [[buffer(1)]]) {"
     "  uint a = ~0u, b = 0; for (uint k = 0; k < 256; k++) {"
     "    uint3 c = uint3(round(t.read(uint2(k * 37 % t.get_width(), k * (t.get_height() - 1) / 255)).rgb * 255));"
     "    uint v = c.b | c.g << 8 | c.r << 16; a = min(a, v); b = max(b, v); } to[at] = uint2(a, b); }";
static uint32_t any(uint32_t n) { return (uint32_t)rand() % n; }
enum { W = 1280, H = 720, PICS = 4, ROUNDS = 600, FLIGHT = 6 };
static const uint8_t *mem[PICS];
static size_t row[PICS];
static atomic_uint older, disorder, heard, told;
static atomic_int handled = -1;
/* the lowest and the highest number in a picture, of all rows but not of all texels */
static void range(int p, uint32_t *lo, uint32_t *hi) {
    *lo = ~0u, *hi = 0;
    for (int y = 0; y < H; y++)
        for (int x = y % 13; x < W; x += 13) {
            const uint32_t v = ((const uint32_t *)(mem[p] + (size_t)y * row[p]))[x] & 0xffffff;
            if (v < *lo) *lo = v;
            if (v > *hi) *hi = v;
        }
}
static void look(int p, uint32_t least, const char *who) {
    uint32_t lo, hi;
    range(p, &lo, &hi);
    if (lo < least && atomic_fetch_add(&older, 1) < 6) printf("  %s of picture %u finds %u in surface %d\n", who, least, lo, p);
}
int main(int argc, char **argv) {
    @autoreleasepool {
        const unsigned seed = argc > 1 ? (unsigned)atoi(argv[1]) : 1;
        const int quit = argc > 2;
        srand(seed);
        NSError *e = nil;
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        id<MTLCommandQueue> q = [d newCommandQueue], q2 = [d newCommandQueue];
        id<MTLLibrary> l = [d newLibraryWithSource:source options:nil error:&e];
        printf("device: %s, seed %u\n", d.name.UTF8String, seed);
        if (!l) return printf("FAIL %s\n", e.description.UTF8String), 1;
        id<MTLComputePipelineState> work = [d newComputePipelineStateWithFunction:[l newFunctionWithName:@"work"] error:&e];
        id<MTLComputePipelineState> see = [d newComputePipelineStateWithFunction:[l newFunctionWithName:@"look"] error:&e];
        id<MTLBuffer> load = [d newBufferWithLength:1 << 20 options:MTLResourceStorageModePrivate];
        MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:W height:H mipmapped:NO];
        td.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
        td.storageMode = MTLStorageModeShared;
        IOSurfaceRef surface[PICS] = {NULL};
        id<MTLTexture> pic[PICS];
        id<MTLBuffer> under = nil;
        for (int i = 0; i < PICS; i++)
            if (i < PICS - 1) {
                surface[i] = IOSurfaceCreate((__bridge CFDictionaryRef) @{(id)kIOSurfaceWidth: @(W), (id)kIOSurfaceHeight: @(H),
                    (id)kIOSurfaceBytesPerElement: @4, (id)kIOSurfacePixelFormat: @((uint32_t)'BGRA')});
                pic[i] = [d newTextureWithDescriptor:td iosurface:surface[i] plane:0];
                mem[i] = IOSurfaceGetBaseAddress(surface[i]), row[i] = IOSurfaceGetBytesPerRow(surface[i]);
            } else {
                row[i] = W * 4;
                under = [d newBufferWithLength:row[i] * H options:MTLResourceStorageModeShared];
                pic[i] = [under newTextureWithDescriptor:td offset:0 bytesPerRow:row[i]];
                mem[i] = under.contents;
            }
        id<MTLSharedEvent> done = [d newSharedEvent], turn = [d newSharedEvent];
        MTLSharedEventListener *listener = [[MTLSharedEventListener alloc] initWithDispatchQueue:dispatch_queue_create("listener", NULL)];
        id<MTLBuffer> found = [d newBufferWithLength:(ROUNDS + 1) * 8 options:MTLResourceStorageModeShared];
        static uint32_t want[ROUNDS];
        id<MTLCommandBuffer> last[FLIGHT] = {nil}, of[PICS] = {nil};
        uint32_t holds[PICS] = {0}, drawn = 0, reads = 0, across = 0, waits = 0, writes = 0, wrong = 0;
        uint64_t turns = 0, after = 0;
        int fresh = -1;
        for (uint32_t r = 0; r < ROUNDS; r++) @autoreleasepool {
            [last[r % FLIGHT] waitUntilCompleted];
            /* often the picture just drawn is read, up to 3 ms later: when it is there for the renderer, but maybe not here */
            const int next = fresh >= 0 && any(2), p = next ? fresh : (int)any(PICS), kind = next ? 7 : (int)any(10);
            if (next) usleep(any(3000));
            fresh = kind < 7 ? p : -1;
            id<MTLCommandBuffer> c = [(kind == 8 ? q2 : q) commandBuffer];
            want[r] = ~0u;
            if (kind != 8 && after) [c encodeWaitForEvent:turn value:after], after = 0; /* the other queue has read it */
            if (kind < 7) { /* a picture, after some work for the card */
                const uint32_t loops = any(4) ? any(300) : 3000, n = ++drawn;
                id<MTLComputeCommandEncoder> en = [c computeCommandEncoder];
                [en setComputePipelineState:work];
                [en setBuffer:load offset:0 atIndex:0];
                [en setBytes:&loops length:4 atIndex:1];
                [en dispatchThreads:MTLSizeMake(1 << 18, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
                [en endEncoding];
                MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
                pass.colorAttachments[0].texture = pic[p];
                pass.colorAttachments[0].loadAction = MTLLoadActionClear;
                pass.colorAttachments[0].storeAction = MTLStoreActionStore;
                pass.colorAttachments[0].clearColor = MTLClearColorMake((n >> 16 & 255) / 255.0, (n >> 8 & 255) / 255.0, (n & 255) / 255.0, 1);
                [[c renderCommandEncoderWithDescriptor:pass] endEncoding];
                [c encodeSignalEvent:done value:n];
                holds[p] = n;
                [done notifyListener:listener atValue:n block:^(id<MTLSharedEvent> ev, uint64_t v) { (void)ev, (void)v; look(p, n, "a listener"), atomic_fetch_add(&told, 1); }];
                [c addCompletedHandler:^(id<MTLCommandBuffer> cb) {
                    look(p, n, "the handler");
                    if (cb.status != MTLCommandBufferStatusCompleted || cb.error) atomic_fetch_add(&disorder, 1);
                    if (atomic_exchange(&handled, (int)r) >= (int)r) atomic_fetch_add(&disorder, 1);
                    atomic_fetch_add(&heard, 1);
                }];
            } else if (kind < 9) { /* a kernel reads one, on this queue or, once this queue has come so far, on another */
                if (kind == 8) {
                    id<MTLCommandBuffer> s = [q commandBuffer];
                    if (after) [s encodeWaitForEvent:turn value:after];
                    [s encodeSignalEvent:turn value:++turns];
                    [s commit];
                    [c encodeWaitForEvent:turn value:turns];
                    across++;
                }
                id<MTLComputeCommandEncoder> en = [c computeCommandEncoder];
                [en setComputePipelineState:see];
                [en setTexture:pic[p] atIndex:0];
                [en setBuffer:found offset:0 atIndex:0];
                [en setBytes:&r length:4 atIndex:1];
                [en dispatchThreadgroups:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
                [en endEncoding];
                if (kind == 8) [c encodeSignalEvent:turn value:after = ++turns];
                want[r] = holds[p], reads++;
            } else { /* the CPU writes one itself, once nothing uses it, for the next that reads it */
                for (int i = 0; i < FLIGHT; i++) [last[i] waitUntilCompleted];
                const uint32_t n = ++drawn;
                if (surface[p]) IOSurfaceLock(surface[p], 0, NULL);
                for (int y = 0; y < H; y++)
                    for (int x = 0; x < W; x++) ((uint32_t *)(mem[p] + (size_t)y * row[p]))[x] = n | 0xff000000;
                if (surface[p]) IOSurfaceUnlock(surface[p], 0, NULL);
                holds[p] = n, writes++;
            }
            [c commit];
            last[r % FLIGHT] = of[p] = c;
            if (quit && r == 60) return printf("PASS left in the middle\n"), fflush(stdout), _exit(0), 0;
            if (kind != 8 && any(6) == 0) { /* the last to touch it is done: exactly that picture */
                uint32_t lo, hi;
                [c waitUntilCompleted];
                range(p, &lo, &hi), waits++;
                if ((lo != holds[p] || hi != holds[p]) && wrong++ < 6) printf("  after a wait: surface %d has %u to %u, not %u\n", p, lo, hi, holds[p]);
            }
        }
        for (int i = 0; i < FLIGHT; i++) [last[i] waitUntilCompleted];
        for (int i = 0; i < 200 && atomic_load(&told) < atomic_load(&heard); i++) usleep(10000);
        printf("%s %u handlers and %u listeners: %u older pictures\n", older || !heard || told != heard ? "FAIL" : "PASS", heard, told, older);
        printf("%s handlers in order, without errors: %u not\n", disorder ? "FAIL" : "PASS", disorder);
        printf("%s %u waits, then the CPU looks: %u wrong\n", wrong ? "FAIL" : "PASS", waits, wrong);
        uint32_t bad = 0;
        for (uint32_t r = 0; r < ROUNDS; r++) {
            const uint32_t *f = (const uint32_t *)found.contents + 2 * r;
            if (want[r] != ~0u && (f[0] != want[r] || f[1] != want[r]) && bad++ < 6) printf("  round %u: a kernel found %u to %u, not %u\n", r, f[0], f[1], want[r]);
        }
        printf("%s %u kernels, %u of them on another queue, after %u pictures by the CPU: %u wrong\n", bad ? "FAIL" : "PASS", reads, across, writes, bad);
        return older || disorder || wrong || bad || told != heard;
    }
}
