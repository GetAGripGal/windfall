/* SPDX-License-Identifier: MIT */
/*
 * Has Core Animation, which draws the macOS desktop, draw a small desktop off screen with the default Metal device: a
 * gradient, windows with rounded corners, shadows and text, and a see-through one. Then times it.
 *   ./windfall-3d-layers --out mac.ppm                                                on the Mac's own GPU
 *   WINDFALL_DEFAULT_DEVICE=1 ./windfall-mac draw ./windfall-3d-layers --out card.ppm    on the card
 * --screen, first: as the window server does it. The target is an IOSurface that every frame has to arrive in, a window moves, and
 * one shows a picture in the compressed layout that macOS's video comes in.
 * --movie, after --screen: a compressed 3840x2160 video behind it all, as a moving wallpaper, with a new picture in every frame.
 * --compare A.ppm B.ppm says how much two pictures differ.
 */
#import <AppKit/AppKit.h>
#import <IOSurface/IOSurface.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#import <VideoToolbox/VideoToolbox.h>

enum { kWidth = 1920, kHeight = 1080 };

static CGColorRef color(CGFloat r, CGFloat g, CGFloat b, CGFloat alpha) { return (CGColorRef)CFAutorelease(CGColorCreateSRGB(r, g, b, alpha)); }
static CGColorRef gray(CGFloat level, CGFloat alpha) { return color(level, level, level, alpha); }

static CALayer *window(CGRect frame, CGFloat alpha, NSString *words) {
    CALayer *w = [CALayer layer];
    w.frame = frame;
    w.cornerRadius = 20;
    w.backgroundColor = gray(0.95, alpha);
    w.borderWidth = 1;
    w.borderColor = gray(0.3, 0.5);
    w.shadowOpacity = 0.5f;
    w.shadowRadius = 24;
    w.shadowOffset = CGSizeMake(0, -12);
    CATextLayer *t = [CATextLayer layer];
    t.frame = CGRectInset(CGRectMake(0, 0, frame.size.width, frame.size.height), 24, 24);
    t.string = words;
    t.fontSize = 28;
    t.wrapped = YES;
    t.foregroundColor = gray(0.1, 1);
    [w addSublayer:t];
    return w;
}

static OSStatus buffer(int w, int h, OSType type, CVPixelBufferRef *out) {
    return CVPixelBufferCreate(NULL, w, h, type, (__bridge CFDictionaryRef)@{ (id)kCVPixelBufferIOSurfacePropertiesKey : @{},
                                                                             (id)kCVPixelBufferMetalCompatibilityKey : @YES }, out);
}

static CVPixelBufferRef gradient(int w, int h, int red) {
    CVPixelBufferRef b = NULL;
    if (buffer(w, h, kCVPixelFormatType_32BGRA, &b)) return NULL;
    CVPixelBufferLockBaseAddress(b, 0);
    for (int y = 0; y < h; ++y) {
        uint8_t *p = (uint8_t *)CVPixelBufferGetBaseAddress(b) + y * CVPixelBufferGetBytesPerRow(b);
        for (int x = 0; x < w; ++x, p += 4) p[0] = x * 255 / w, p[1] = y * 255 / h, p[2] = red, p[3] = 255;
    }
    CVPixelBufferUnlockBaseAddress(b, 0);
    return b;
}

/* 10-bit YCbCr 4:2:0, compressed ('&xv0'), as the moving wallpaper's */
enum { kPacked = kCVPixelFormatType_Lossless_420YpCbCr10PackedBiPlanarVideoRange };
static VTPixelTransferSessionRef session;

/* nil: this Mac makes none */
static CALayer *video(void) {
    enum { kW = 640, kH = 360 };
    CVPixelBufferRef plain = gradient(kW, kH, 128), packed = NULL;
    CALayer *l = nil;
    OSStatus r = plain ? buffer(kW, kH, kPacked, &packed) : -1;
    if (!r) r = VTPixelTransferSessionCreate(NULL, &session);
    if (!r) r = VTPixelTransferSessionTransferImage(session, plain, packed);
    if (!r) {
        IOSurfaceRef s = CVPixelBufferGetIOSurface(packed);
        l = [CALayer layer];
        l.frame = CGRectMake(1240, 640, kW, kH);
        l.contents = (__bridge id)s;
        printf("a video picture of type 0x%08x\n", IOSurfaceGetPixelFormat(s));
    } else {
        printf("no compressed video picture here: %d\n", (int)r);
    }
    if (plain) CVPixelBufferRelease(plain);
    if (packed) CVPixelBufferRelease(packed);
    return l;
}

/* The next picture of the movie. As a video decoder does, it uses its few surfaces again, each time with another picture. */
static BOOL next_picture(CALayer *l, int i) {
    enum { kW = 3840, kH = 2160, kPictures = 5, kSurfaces = 3 };
    static CVPixelBufferRef pictures[kPictures], surfaces[kSurfaces];
    if (!session) return NO;
    for (int k = 0; k < kPictures; ++k)
        if (!pictures[k] && !(pictures[k] = gradient(kW, kH, 30 + k * 50))) return NO;
    CVPixelBufferRef to = surfaces[i % kSurfaces];
    if (!to && buffer(kW, kH, kPacked, &to)) return NO;
    surfaces[i % kSurfaces] = to;
    if (VTPixelTransferSessionTransferImage(session, pictures[i % kPictures], to)) return NO;
    l.contents = (__bridge id)CVPixelBufferGetIOSurface(to);
    return YES;
}

static CALayer *desktop(void) {
    CAGradientLayer *root = [CAGradientLayer layer];
    root.frame = CGRectMake(0, 0, kWidth, kHeight);
    root.colors = @[ (__bridge id)color(0.1, 0.2, 0.6, 1),
                     (__bridge id)color(0.9, 0.4, 0.3, 1) ];
    [root addSublayer:window(CGRectMake(160, 300, 900, 600), 1, @"A window with a shadow, rounded corners and text")];
    [root addSublayer:window(CGRectMake(760, 160, 900, 600), 0.7, @"A see-through window over it")];
    CALayer *dock = window(CGRectMake(560, 20, 800, 100), 0.5, @"");
    for (int i = 0; i < 8; ++i) {
        CALayer *icon = [CALayer layer];
        icon.frame = CGRectMake(24 + i * 95, 14, 72, 72);
        icon.cornerRadius = 16;
        icon.masksToBounds = YES;
        icon.backgroundColor = color(0.2 + i * 0.1, 0.9 - i * 0.1, 0.5, 1);
        [dock addSublayer:icon];
    }
    [root addSublayer:dock];
    return root;
}

static int compare(const char *one, const char *other) {
    NSData *a = [NSData dataWithContentsOfFile:@(one)], *b = [NSData dataWithContentsOfFile:@(other)];
    if (!a.length || a.length != b.length) return printf("FAIL the pictures have other sizes\n"), 1;
    const uint8_t *p = a.bytes, *q = b.bytes;
    size_t differ = 0, far = 0;
    int most = 0;
    for (size_t i = 0; i < a.length; ++i) {
        const int d = abs(p[i] - q[i]);
        differ += d > 0;
        far += d > 8;
        most = MAX(most, d);
    }
    printf("%zu of %zu bytes differ, %zu by more than 8, at most by %d\n", differ, (size_t)a.length, far, most);
    return far > a.length / 1000;
}

static int by_size(const void *a, const void *b) {
    const double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

int main(int argc, char **argv) {
    @autoreleasepool {
        const BOOL screen = argc > 1 && !strcmp(argv[1], "--screen");
        if (screen) --argc, ++argv;
        const BOOL movie = screen && argc > 1 && !strcmp(argv[1], "--movie");
        if (movie) --argc, ++argv;
        if (argc == 4 && !strcmp(argv[1], "--compare")) return compare(argv[2], argv[3]);
        id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
        id<MTLCommandQueue> queue = [dev newCommandQueue];
        MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:kWidth height:kHeight mipmapped:NO];
        d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
        d.storageMode = screen ? MTLStorageModeShared : MTLStorageModePrivate;
        IOSurfaceRef surface = !screen ? NULL : IOSurfaceCreate((__bridge CFDictionaryRef)@{
            (id)kIOSurfaceWidth : @(kWidth), (id)kIOSurfaceHeight : @(kHeight), (id)kIOSurfaceBytesPerElement : @4,
            (id)kIOSurfacePixelFormat : @((uint32_t)'BGRA') });
        id<MTLTexture> target = surface ? [dev newTextureWithDescriptor:d iosurface:surface plane:0] : [dev newTextureWithDescriptor:d];
        id<MTLBuffer> back = [dev newBufferWithLength:kWidth * kHeight * 4 options:MTLResourceStorageModeShared];
        if (!queue || !target || !back) return printf("FAIL no Metal device\n"), 1;
        printf("%s\n", dev.name.UTF8String);

        CARenderer *renderer = [CARenderer rendererWithMTLTexture:target options:@{ kCARendererMetalCommandQueue : queue }];
        if (!renderer) return printf("FAIL no CARenderer\n"), 1;
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        CALayer *root = desktop();
        CALayer *moving = root.sublayers[1], *picture = screen ? video() : nil, *wallpaper = nil;
        if (picture) [root addSublayer:picture];
        if (movie) {
            wallpaper = [CALayer layer];
            wallpaper.frame = root.frame;
            [root insertSublayer:wallpaper atIndex:0];
        }
        renderer.layer = root;
        renderer.bounds = root.frame;
        [CATransaction commit];
        [CATransaction flush];

        const int kFrames = screen ? 640 : 200; /* over 300 at a time: the desktop's renderer then logs where the time went */
        double sum = 0, took[640];
        const CGPoint home = moving.position;
        for (int i = 0; i <= kFrames; ++i) {
            @autoreleasepool {
                double start = CACurrentMediaTime();
                if (screen) {
                    [CATransaction begin];
                    [CATransaction setDisableActions:YES];
                    if (wallpaper && !next_picture(wallpaper, i)) return printf("FAIL no compressed video here\n"), 1;
                    start = CACurrentMediaTime(); /* a decoder's work isn't the desktop's */
                    moving.position = CGPointMake(home.x - (kFrames - i) % 160, home.y);
                    [CATransaction commit];
                    [CATransaction flush];
                }
                [renderer beginFrameAtTime:CACurrentMediaTime() timeStamp:NULL];
                [renderer addUpdateRect:renderer.bounds];
                [renderer render];
                [renderer endFrame];
                id<MTLCommandBuffer> cb = [queue commandBuffer];
                if (i == kFrames) {
                    id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
                    [blit copyFromTexture:target sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                                 sourceSize:MTLSizeMake(kWidth, kHeight, 1) toBuffer:back destinationOffset:0
                     destinationBytesPerRow:kWidth * 4 destinationBytesPerImage:kWidth * kHeight * 4];
                    [blit endEncoding];
                }
                [cb commit];
                [cb waitUntilCompleted];
                if (cb.status == MTLCommandBufferStatusError) return printf("FAIL %s\n", cb.error.localizedDescription.UTF8String), 1;
                const double ms = (CACurrentMediaTime() - start) * 1000;
                if (i) sum += ms; /* the first one compiles shaders */
                if (i < kFrames) took[i] = ms;
            }
        }
        printf("%d frames of %dx%d in %.2f ms each\n", kFrames, kWidth, kHeight, sum / kFrames);

        if (screen) {
            const int first = 40, n = kFrames - first;
            qsort(took + first, n, sizeof *took, by_size);
            printf("after %d frames: half within %.2f ms, 99 of 100 within %.2f ms, longest %.2f ms\n", first, took[first + n / 2],
                   took[first + n * 99 / 100], took[kFrames - 1]);
        }

        const uint8_t *p = surface ? IOSurfaceGetBaseAddress(surface) : back.contents;
        const size_t row = surface ? IOSurfaceGetBytesPerRow(surface) : kWidth * 4;
        if (surface) IOSurfaceLock(surface, kIOSurfaceLockReadOnly, NULL);
        NSMutableData *out = [NSMutableData dataWithData:[[NSString stringWithFormat:@"P6\n%d %d\n255\n", kWidth, kHeight] dataUsingEncoding:NSASCIIStringEncoding]];
        size_t drawn = 0;
        for (size_t i = 0; i < kWidth * kHeight; ++i) {
            const uint8_t *px = p + i / kWidth * row + i % kWidth * 4, rgb[3] = { px[2], px[1], px[0] };
            drawn += rgb[0] || rgb[1] || rgb[2];
            [out appendBytes:rgb length:3];
        }
        if (argc == 3 && !strcmp(argv[1], "--out") && ![out writeToFile:@(argv[2]) atomically:YES]) return printf("FAIL can't write %s\n", argv[2]), 1;
        if (drawn < kWidth * kHeight / 2) return printf("FAIL %zu of %d pixels are drawn\n", drawn, kWidth * kHeight), 1;
        printf("ok\n");
    }
    return 0;
}
