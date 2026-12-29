/* SPDX-License-Identifier: MIT
 * malum_xr_alpha.h - RGB10A8_2P_XR10 (550/551), whose alpha is in a plane of its own, as BGRA10_XR (552/553), which has it in the
 * texel (malum_xr.h). Without it, half-transparent white in an app's window was solid white. */
#ifndef MALUM_XR_ALPHA_H
#define MALUM_XR_ALPHA_H
#include <stddef.h>
#include <stdint.h>

static inline int malum_xr_solid(const uint8_t *alpha, size_t pitch, size_t w, size_t h) {
    for (size_t y = 0; y < h; y++, alpha += pitch) {
        uint8_t all = 0xff;
        for (size_t x = 0; x < w; x++) all &= alpha[x];
        if (all != 0xff) return 0;
    }
    return 1;
}
/* A code c is (c - 384) / 510, so alpha a / 255 is 384 + 2 a. A texel of 0 was never drawn: black */
static inline void malum_xr_with_alpha(uint64_t *out, const void *color, size_t pitch, const uint8_t *alpha, size_t alpha_pitch,
                                       size_t w, size_t h) {
    for (size_t y = 0; y < h; y++, out += w, alpha += alpha_pitch, color = (const uint8_t *)color + pitch) {
        const uint32_t *px = (const uint32_t *)color;
        for (size_t x = 0; x < w; x++) {
            const uint64_t v = px[x] ? px[x] : 384u * 0x100401u;
            out[x] = (v & 1023) << 6 | (v >> 10 & 1023) << 22 | (v >> 20 & 1023) << 38 | (uint64_t)(384u + 2u * alpha[x]) << 54;
        }
    }
}
#endif
