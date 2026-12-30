/* SPDX-License-Identifier: MIT */
/*
 * Draws a heavy 3D scene in a window with the default Metal device, for a few seconds, and times it:
 *   ./windfall-3d-window                                              on the Mac's own GPU
 *   WINDFALL_DEFAULT_DEVICE=1 ./windfall-mac draw ./windfall-3d-window   on the card
 * Options: --size WxH (pixels, 1280x720), --full (cover the screen), --screen N|card (0: the main one; card: the
 * display of "windfall-amdgpu desktop"), --seconds N (10), --rounds N (the shader's work, 2000), --no-vsync.
 * The bars and the moving line show tearing: the line has to be straight. Start it in the logged-in desktop (Terminal).
 */
#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#include <objc/runtime.h>
#include <simd/simd.h>
#include <stdatomic.h>

static NSString *const kSource = @"#include <metal_stdlib>\n"
    "using namespace metal;\n"
    "struct Args { float4x4 view; float t; float aspect; int rounds; };\n"
    "struct Out { float4 position [[position]]; float3 color; float2 at; };\n"
    "vertex Out back_vertex(uint v [[vertex_id]], constant Args &a [[buffer(0)]]) {\n"
    "    Out o; o.position = float4(v == 1 ? 3 : -1, v == 2 ? 3 : -1, 0.999, 1); o.at = o.position.xy * 0.5 + 0.5; o.color = 0; return o; }\n"
    "fragment float4 back_fragment(Out in [[stage_in]], constant Args &a [[buffer(0)]]) {\n"
    "    float3 c = float3(in.at, a.t); for (int k = 0; k < a.rounds; ++k) c = fract(c * 1.7 + sin(c.yzx * 3.1));\n"
    "    const uint bar = 7 - uint(in.at.x * 8); float3 color = float3((bar >> 1) & 1, (bar >> 2) & 1, bar & 1) * 0.8;\n"
    "    const float line = fract(a.t * 0.25); if (in.at.x > line && in.at.x < line + 0.02) color = 1;\n"
    "    return float4(color + c * 0.02, 1); }\n"
    "vertex Out box_vertex(uint v [[vertex_id]], uint i [[instance_id]], constant Args &a [[buffer(0)]]) {\n"
    "    const uint b = 1u << v; const float3 corner = select(float3(-1), float3(1), (uint3(0x287a, 0x02af, 0x31e3) & b) != 0);\n"
    "    const float r = a.t + i * 0.37; float3 q = float3(corner.x * cos(r) - corner.z * sin(r), corner.y, corner.x * sin(r) + corner.z * cos(r));\n"
    "    Out o; o.position = a.view * float4(q * 0.5 + float3(int(i % 16) * 2 - 15, int(i / 16) * 2 - 7, -20), 1);\n"
    "    o.color = 0.5 + 0.5 * corner; o.at = 0; return o; }\n"
    "fragment float4 box_fragment(Out in [[stage_in]]) { return float4(in.color, 1); }\n";

struct args { simd_float4x4 view; float t, aspect; int rounds; };

static int fail(const char *what, NSError *e) {
    printf("FAIL %s: %s\n", what, e ? e.localizedDescription.UTF8String : "nothing came back");
    return 1;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    @autoreleasepool {
        int w = 1280, h = 720, seconds = 10, rounds = 2000;
        bool full = false, vsync = true;
        const char *where = "0";
        for (int i = 1; i < argc; ++i) {
            const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : "";
            if (!strcmp(a, "--full")) full = true;
            else if (!strcmp(a, "--no-vsync")) vsync = false;
            else if (!strcmp(a, "--size") && sscanf(v, "%dx%d", &w, &h) == 2) ++i;
            else if (!strcmp(a, "--seconds") && (seconds = atoi(v)) > 0) ++i;
            else if (!strcmp(a, "--rounds") && *v) rounds = atoi(v), ++i;
            else if (!strcmp(a, "--screen") && *v) where = v, ++i;
            else return printf("see the top of test_window.m for the options, not %s\n", a), 2;
        }
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        NSScreen *screen = nil;
        CGDirectDisplayID newest = 0;
        for (NSUInteger i = 0; i < NSScreen.screens.count; ++i) {
            NSScreen *s = NSScreen.screens[i];
            const CGDirectDisplayID id = [s.deviceDescription[@"NSScreenNumber"] unsignedIntValue];
            if (strcmp(where, "card") ? atoi(where) == (int)i : (CGDisplayVendorNumber(id) == 0x1002 || CGDisplayVendorNumber(id) == 0x10de) && id > newest)
                screen = s, newest = id;
        }
        if (!screen) return fail("screen", nil);
        const CGFloat scale = screen.backingScaleFactor;
        if (full) w = (int)(screen.frame.size.width * scale), h = (int)(screen.frame.size.height * scale);
        const NSRect frame = full ? screen.frame
                                  : NSMakeRect(screen.frame.origin.x + 40, screen.frame.origin.y + 40, w / scale, h / scale);
        NSWindow *window = [[NSWindow alloc] initWithContentRect:frame styleMask:NSWindowStyleMaskBorderless
                                                         backing:NSBackingStoreBuffered defer:NO];
        if (full) window.level = NSScreenSaverWindowLevel;

        id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
        if (!dev) return fail("device", nil);
        printf("device: %s (%s), %dx%d on %s\n", dev.name.UTF8String, class_getName(object_getClass(dev)), w, h,
               screen.localizedName.UTF8String);
        CAMetalLayer *layer = [CAMetalLayer layer];
        layer.device = dev;
        layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
        layer.drawableSize = CGSizeMake(w, h);
        layer.contentsScale = scale;
        layer.displaySyncEnabled = vsync;
        layer.opaque = YES;
        window.contentView.layer = layer;
        window.contentView.wantsLayer = YES;
        [window orderFrontRegardless];

        NSError *e = nil;
        id<MTLLibrary> lib = [dev newLibraryWithSource:kSource options:nil error:&e];
        if (!lib) return fail("library", e);
        id<MTLRenderPipelineState> pipes[2];
        for (int i = 0; i < 2; ++i) {
            MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
            d.vertexFunction = [lib newFunctionWithName:i ? @"box_vertex" : @"back_vertex"];
            d.fragmentFunction = [lib newFunctionWithName:i ? @"box_fragment" : @"back_fragment"];
            d.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
            d.depthAttachmentPixelFormat = MTLPixelFormatDepth32Float;
            if (!(pipes[i] = [dev newRenderPipelineStateWithDescriptor:d error:&e])) return fail("pipeline", e);
        }
        MTLDepthStencilDescriptor *dd = [MTLDepthStencilDescriptor new];
        dd.depthCompareFunction = MTLCompareFunctionLess;
        dd.depthWriteEnabled = YES;
        id<MTLDepthStencilState> depthState = [dev newDepthStencilStateWithDescriptor:dd];
        MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth32Float
                                                                                     width:w height:h mipmapped:NO];
        td.usage = MTLTextureUsageRenderTarget;
        td.storageMode = MTLStorageModePrivate;
        id<MTLTexture> depth = [dev newTextureWithDescriptor:td];
        id<MTLCommandQueue> queue = [dev newCommandQueue];
        id<MTLRenderPipelineState> back = pipes[0], box = pipes[1];

        [NSThread detachNewThreadWithBlock:^{
          static _Atomic uint64_t done, busyUs;
          static _Atomic int failed;
          const float n = 1, f = 200, s = 1.2f;
          struct args a = {{{{s * h / w, 0, 0, 0}, {0, s, 0, 0}, {0, 0, f / (n - f), -1}, {0, 0, n * f / (n - f), 0}}},
                           0, (float)w / h, rounds};
          const double t0 = CACurrentMediaTime();
          double lineAt = t0, waited = 0;
          uint64_t lineDone = 0, lineBusy = 0, sent = 0, none = 0;
          for (double now = t0; now - t0 < seconds && !failed; now = CACurrentMediaTime()) {
              @autoreleasepool {
                  id<CAMetalDrawable> drawable = [layer nextDrawable];
                  const double got = CACurrentMediaTime();
                  waited += got - now;
                  if (!drawable) { ++none; continue; }
                  a.t = (float)(got - t0);
                  MTLRenderPassDescriptor *p = [MTLRenderPassDescriptor renderPassDescriptor];
                  p.colorAttachments[0].texture = drawable.texture;
                  p.colorAttachments[0].loadAction = MTLLoadActionClear;
                  p.colorAttachments[0].storeAction = MTLStoreActionStore;
                  p.depthAttachment.texture = depth;
                  p.depthAttachment.loadAction = MTLLoadActionClear;
                  p.depthAttachment.storeAction = MTLStoreActionDontCare;
                  p.depthAttachment.clearDepth = 1;
                  id<MTLCommandBuffer> cb = [queue commandBuffer];
                  id<MTLRenderCommandEncoder> r = [cb renderCommandEncoderWithDescriptor:p];
                  [r setDepthStencilState:depthState];
                  [r setVertexBytes:&a length:sizeof a atIndex:0];
                  [r setFragmentBytes:&a length:sizeof a atIndex:0];
                  [r setRenderPipelineState:back];
                  [r drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
                  [r setRenderPipelineState:box];
                  [r drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:14 instanceCount:128];
                  [r endEncoding];
                  [cb presentDrawable:drawable];
                  const double committed = CACurrentMediaTime();
                  [cb addCompletedHandler:^(id<MTLCommandBuffer> c) {
                    if (c.status != MTLCommandBufferStatusCompleted && !failed++) fail("a frame", c.error);
                    busyUs += (uint64_t)((CACurrentMediaTime() - committed) * 1e6);
                    ++done;
                  }];
                  [cb commit];
                  ++sent;
                  if (got - lineAt >= 2) {
                      const uint64_t d = done - lineDone, u = busyUs - lineBusy;
                      printf("  %.1f frames a second, commit to completed %.1f ms, waiting for a drawable %.1f ms\n",
                             d / (got - lineAt), d ? u / 1e3 / d : 0.0, d ? waited * 1e3 / d : 0.0);
                      lineAt = got, lineDone += d, lineBusy += u, waited = 0;
                  }
              }
          }
          const double took = CACurrentMediaTime() - t0;
          printf("RESULT: %llu frames in %.1f s, %.1f a second, commit to completed %.1f ms%s\n", done, took, done / took,
                 done ? busyUs / 1e3 / done : 0.0, failed ? ", FAILED" : "");
          if (none) printf("%llu times there was no drawable\n", none);
          if (sent - done > 3) printf("%llu frames never completed\n", sent - done);
          exit(failed || !done);
        }];
        [app run];
    }
    return 0;
}
