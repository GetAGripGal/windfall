/*
 * SPDX-License-Identifier: MIT
 * One texture that is drawn into again and again while the pictures of it are still being copied to host memory (windfall
 * #317): each has to be the frame it was taken of. This is below malum_appd.c, which waits for a texture's last picture before
 * it sends more. radeonsi/build.sh builds it with WINDFALL_TESTS=1. With nvidia_kernel.c in the driver extension's place
 * test_app_pictures.sh runs it, and it runs on a card as it is.
 *   test_pictures [WIDTH HEIGHT FRAMES]
 */
#include "air_metal.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { AHEAD = 3 };
static char why[300];
static int fail(const char *what) { return printf("%s: %s\n", what, why), 1; }
int main(int argc, char **argv) {
    const uint32_t w = argc > 2 ? (uint32_t)atoi(argv[1]) : 640, h = argc > 2 ? (uint32_t)atoi(argv[2]) : 360,
                   frames = argc > 3 ? (uint32_t)atoi(argv[3]) : 400;
    struct rwa_device *dev = rwa_device_open(why, sizeof why);
    if (!dev) return fail("no card");
    printf("%s\n", rwa_device_name(dev));
    rwa_draw_wait(0);
    const struct rwa_texture_shape shape = {80, 2, w, h, 1, 1, 1, 1, 5}; /* BGRA, two dimensions, drawn into and sampled */
    struct rwa_texture *t = rwa_texture_create(dev, &shape, why, sizeof why);
    struct rwa_picture *p[AHEAD];
    uint8_t *px = malloc((size_t)w * h * 4);
    if (!t || !px) return fail("no texture");
    for (int i = 0; i < AHEAD; i++) if (!(p[i] = rwa_picture_create(dev))) return fail("no picture");
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    uint32_t bad = 0;
    for (uint32_t f = 0; f < frames + AHEAD; f++) {
        if (f >= AHEAD) { // the oldest one
            const uint32_t was = f - AHEAD;
            if (rwa_picture_wait(p[f % AHEAD], px, (size_t)w * 4, why, sizeof why)) return fail("a picture");
            rwa_picture_end(p[f % AHEAD]);
            const uint8_t want = (uint8_t)(1 + was % 255);
            size_t at = 0;
            while (at < (size_t)w * h * 4 && px[at] == want) at++;
            if (at < (size_t)w * h * 4 && !bad++) printf("frame %u: %u, not %u at %zu\n", was, px[at], want, at);
        }
        if (f >= frames) continue;
        float color[1][4];
        for (int k = 0; k < 4; k++) color[0][k] = (float)(1 + f % 255) / 255;
        if (rwa_clear_pass(&t, 1, 1, color, NULL, NULL, NULL, why, sizeof why)) return fail("a clear");
        if (rwa_picture_begin(p[f % AHEAD], t)) return printf("no picture of it\n"), 1;
    }
    clock_gettime(CLOCK_MONOTONIC, &b);
    printf("%u frames of %u x %u, %u wrong, %.0f a second\n", frames, w, h, bad,
           frames / ((double)(b.tv_sec - a.tv_sec) + (double)(b.tv_nsec - a.tv_nsec) / 1e9));
    for (int i = 0; i < AHEAD; i++) rwa_picture_destroy(p[i]);
    return bad != 0;
}
