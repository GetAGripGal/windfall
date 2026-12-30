// SPDX-License-Identifier: MIT
// What stays in an IOSurface: texels beside a texture that is narrower than it, and all of it when the pass over it could not run.
// clang -O2 -fobjc-arc -framework Metal -framework Foundation -framework IOSurface -framework CoreGraphics test_app_surface_skip.m -o surface_skip
// The first two hold on any Metal. The others are about Windfall only: Metal promises nothing about a command buffer that failed.
// They need a renderer that cannot make a texture of 16384x16384 RGBA32Float (4 GB): llvmpipe can't, and says so when a pass uses it.
// Where it can, they are left out.
#import <Foundation/Foundation.h>
#import <IOSurface/IOSurface.h>
#import <Metal/Metal.h>
#include <stdio.h>

enum { TRIES = 20 };
static id<MTLDevice> d;
static IOSurfaceRef surface(unsigned w, unsigned h) {
    return IOSurfaceCreate((__bridge CFDictionaryRef) @{(id)kIOSurfaceWidth: @(w), (id)kIOSurfaceHeight: @(h),
        (id)kIOSurfaceBytesPerElement: @4, (id)kIOSurfacePixelFormat: @((uint32_t)'BGRA')});
}
static void fill(IOSurfaceRef s, uint32_t bgra) {
    IOSurfaceLock(s, 0, NULL);
    for (size_t y = 0; y < IOSurfaceGetHeight(s); y++)
        for (size_t x = 0; x < IOSurfaceGetWidth(s); x++)
            ((uint32_t *)((uint8_t *)IOSurfaceGetBaseAddress(s) + y * IOSurfaceGetBytesPerRow(s)))[x] = bgra;
    IOSurfaceUnlock(s, 0, NULL);
}
/* how many texels of columns x0 to x1 - 1 are something else */
static unsigned others(IOSurfaceRef s, size_t x0, size_t x1, uint32_t want) {
    unsigned n = 0;
    IOSurfaceLock(s, kIOSurfaceLockReadOnly, NULL);
    for (size_t y = 0; y < IOSurfaceGetHeight(s); y++)
        for (size_t x = x0; x < x1; x++)
            n += ((const uint32_t *)((const uint8_t *)IOSurfaceGetBaseAddress(s) + y * IOSurfaceGetBytesPerRow(s)))[x] != want;
    IOSurfaceUnlock(s, kIOSurfaceLockReadOnly, NULL);
    return n;
}
static id<MTLTexture> texture(IOSurfaceRef s, MTLPixelFormat f, unsigned w, unsigned h) {
    MTLTextureDescriptor *t = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:f width:w height:h mipmapped:NO];
    t.usage = MTLTextureUsageRenderTarget;
    t.storageMode = s ? MTLStorageModeShared : MTLStorageModePrivate;
    return s ? [d newTextureWithDescriptor:t iosurface:s plane:0] : [d newTextureWithDescriptor:t];
}
static void clear(id<MTLCommandBuffer> c, id<MTLTexture> t, id<MTLTexture> second, uint32_t bgra) {
    MTLRenderPassDescriptor *r = [MTLRenderPassDescriptor renderPassDescriptor];
    for (int i = 0; i < 1 + (second != nil); i++) {
        r.colorAttachments[i].texture = i ? second : t;
        r.colorAttachments[i].loadAction = MTLLoadActionClear;
        r.colorAttachments[i].storeAction = MTLStoreActionStore;
        r.colorAttachments[i].clearColor = MTLClearColorMake((bgra >> 16 & 255) / 255.0, (bgra >> 8 & 255) / 255.0, (bgra & 255) / 255.0, 1);
    }
    [[c renderCommandEncoderWithDescriptor:r] endEncoding];
}
static int failed;
static void say(const char *n, int bad) { printf("%s %s: %d of %d wrong\n", bad ? "FAIL" : "PASS", n, bad, TRIES); failed |= bad; }

int main(void) { @autoreleasepool {
    setvbuf(stdout, NULL, _IOLBF, 0);
    d = MTLCreateSystemDefaultDevice();
    printf("%s\n", d.name.UTF8String);
    id<MTLCommandQueue> q = [d newCommandQueue];
    const uint32_t red = 0xffff0000u, green = 0xff00ff00u;
    for (int whole = 0; whole < 2; whole++) { /* 65 texels: a row has room for more, which nobody sees */
        const unsigned w = whole ? 65 : 128, tw = whole ? 65 : 64;
        IOSurfaceRef s = surface(w, 64);
        id<MTLTexture> t = texture(s, MTLPixelFormatBGRA8Unorm, tw, 64);
        int bad = 0;
        for (uint32_t r = 1; r <= TRIES; r++) @autoreleasepool {
            const uint32_t old = 0xff330000u + r;
            fill(s, old);
            id<MTLCommandBuffer> c = [q commandBuffer];
            clear(c, t, nil, red), [c commit], [c waitUntilCompleted];
            bad += c.status != MTLCommandBufferStatusCompleted || others(s, 0, tw, red) || others(s, tw, w, old);
        }
        say(whole ? "a texture as wide as its surface" : "the texels beside a texture narrower than its surface", bad);
        CFRelease(s);
    }
    if ([d.name hasPrefix:@"Apple"]) return failed != 0; /* Windfall's device has the card's name */
    id<MTLTexture> none = texture(NULL, MTLPixelFormatRGBA32Float, 16384, 16384);
    {
        id<MTLCommandBuffer> c = [q commandBuffer];
        clear(c, none, nil, green), [c commit], [c waitUntilCompleted];
        if (c.status == MTLCommandBufferStatusCompleted) { printf("     no refused passes: this card can make that texture\n"); return failed != 0; }
    }
    for (int kind = 0; kind < 3; kind++) {
        int bad = 0;
        for (uint32_t r = 1; r <= TRIES; r++) @autoreleasepool {
            IOSurfaceRef s = surface(64, 64);
            id<MTLTexture> t = texture(s, MTLPixelFormatBGRA8Unorm, 64, 64);
            uint32_t old = 0xff550000u + r;
            fill(s, old);
            if (kind == 1) { id<MTLCommandBuffer> c = [q commandBuffer]; clear(c, t, nil, old = red), [c commit], [c waitUntilCompleted]; }
            id<MTLCommandBuffer> c = [q commandBuffer];
            if (kind == 2) clear(c, t, nil, green), clear(c, none, nil, green);
            else clear(c, none, t, green);
            [c commit], [c waitUntilCompleted];
            /* 2: the first pass ran, so its picture or the old one, but nothing else */
            bad += c.status != MTLCommandBufferStatusError || (others(s, 0, 64, old) && (kind < 2 || others(s, 0, 64, green)));
            if (r == 1) printf("     then the surface has 0x%08x, before 0x%08x\n", ({ IOSurfaceLock(s, 1, NULL); uint32_t v = *(uint32_t *)IOSurfaceGetBaseAddress(s); IOSurfaceUnlock(s, 1, NULL); v; }), old);
            CFRelease(s);
        }
        static const char *const names[] = {"a refused pass, the first over its texture", "a refused pass after a good frame", "a refused pass behind a good one"};
        say(names[kind], bad);
    }
    /* one pass that is refused in every frame must not freeze a window: from the second frame on, its texture has a picture */
    for (int good = 0; good < 2; good++) {
        IOSurfaceRef s = surface(64, 64);
        id<MTLTexture> t = texture(s, MTLPixelFormatBGRA8Unorm, 64, 64);
        int bad = 0;
        for (uint32_t r = 0; r <= TRIES; r++) @autoreleasepool {
            id<MTLCommandBuffer> c = [q commandBuffer];
            if (good) clear(c, t, nil, 0xff000100u + r), clear(c, none, nil, green);
            else clear(c, none, nil, green), clear(c, t, nil, 0xff000100u + r);
            [c commit], [c waitUntilCompleted];
            bad += r && others(s, 0, 64, 0xff000100u + r);
        }
        say(good ? "frames with a refused pass behind the good one" : "frames with a refused pass before the good one", bad);
        CFRelease(s);
    }
    return failed != 0;
} }
