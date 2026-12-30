/* SPDX-License-Identifier: MIT
 * malum_xr.h: every 10-bit code there and back, and known values.
 * cc -Irenderer/metal renderer/test/test_xr.c -lm && ./a.out */
#include "malum_xr.h"
#include "malum_xr_alpha.h"
#include <stdio.h>
#include <string.h>

static int bad;
#define CHECK(c) do { if (!(c)) printf("line %d: %s\n", __LINE__, #c), bad = 1; } while (0)

int main(void) {
    uint16_t half[1024 * 4], wide[1024 * 4], wback[1024 * 4];
    uint32_t in[1024], back[1024];

    /* every code survives the trip through half floats, in every format */
    for (unsigned fmt = 550; fmt <= 555; fmt++) {
        for (unsigned c = 0; c < 1024; c++) {
            in[c] = c << 20 | (1023 - c) << 10 | c;
            for (int k = 0; k < 4; k++) wide[c * 4 + k] = (uint16_t)((k & 1 ? c : 1023 - c) << 6);
        }
        if (malum_xr_bpp(fmt) == 8) {
            malum_xr_to_half(half, sizeof half, wide, sizeof wide, fmt, 1024, 1);
            malum_xr_from_half(wback, sizeof wback, half, sizeof half, fmt, 1024, 1);
            CHECK(!memcmp(wide, wback, sizeof wide));
        } else {
            malum_xr_to_half(half, sizeof half, in, sizeof in, fmt, 1024, 1);
            malum_xr_from_half(back, sizeof back, half, sizeof half, fmt, 1024, 1);
            CHECK(!memcmp(in, back, sizeof in));
        }
    }

    /* red 1, green 0, blue -384/510; no alpha is 1 */
    uint32_t px = 894u << 20 | 384u << 10 | 0u;
    malum_xr_to_half(half, 8, &px, 4, 554, 1, 1);
    CHECK(half[0] == 0x3c00 && (half[1] & 0x7fff) == 0 && half[3] == 0x3c00);
    CHECK(fabsf(malum_half_to_f(half[2]) + 0.752941f) < 0.001f);
    /* sRGB code for 0.5 is linear 0.214 */
    px = (384u + 255u) << 20;
    malum_xr_to_half(half, 8, &px, 4, 555, 1, 1);
    CHECK(fabsf(malum_half_to_f(half[0]) - 0.21404f) < 0.001f);
    /* BGRA order in the wide format */
    uint16_t w1[4] = {384 << 6, 384 << 6, 894 << 6, 639 << 6};
    malum_xr_to_half(half, 8, w1, 8, 552, 1, 1);
    CHECK(half[0] == 0x3c00 && (half[2] & 0x7fff) == 0 && fabsf(malum_half_to_f(half[3]) - 0.5f) < 0.001f);
    /* infinity and NaN stay inside the range; pitches are honored */
    uint16_t odd[4] = {0x7c00, 0xfc00, 0x7e00, 0x3c00};
    malum_xr_from_half(&px, 4, odd, 8, 554, 1, 1);
    CHECK(px == (1023u << 20 | 0u << 10 | 384u));
    uint32_t rows[6] = {894, 0, 0, 384, 0, 0};
    malum_xr_to_half(half, 16, rows, 12, 554, 1, 2);
    CHECK(half[2] == 0x3c00 && (half[10] & 0x7fff) == 0);

    /* alpha from a second plane: a half-transparent white, an opaque red and one that was never drawn, with pitches */
    const uint32_t color[2][4] = {{894u << 20 | 894u << 10 | 894u, 894u << 20 | 384u << 10 | 384u, 0, 0}, {384u << 20 | 894u << 10 | 384u, 0, 0, 0}};
    const uint8_t alpha[2][5] = {{128, 255, 0, 9, 9}, {255, 0, 0, 9, 9}};
    uint64_t joined[6];
    malum_xr_with_alpha(joined, color, sizeof color[0], alpha[0], sizeof alpha[0], 3, 2);
    malum_xr_to_half(half, 24, joined, 24, 552, 3, 2);
    CHECK(half[0] == 0x3c00 && half[1] == 0x3c00 && half[2] == 0x3c00 && fabsf(malum_half_to_f(half[3]) - 128 / 255.0f) < 0.001f);
    CHECK(half[4] == 0x3c00 && !(half[5] & 0x7fff) && !(half[6] & 0x7fff) && half[7] == 0x3c00);
    CHECK(!(half[8] & 0x7fff) && !(half[9] & 0x7fff) && !(half[10] & 0x7fff) && !(half[11] & 0x7fff));
    CHECK(!(half[12] & 0x7fff) && half[13] == 0x3c00 && half[15] == 0x3c00);
    CHECK(!malum_xr_solid(alpha[0], 5, 3, 2) && malum_xr_solid(alpha[0] + 1, 5, 1, 1));

    /* 10-bit texels that the card made: every code from 0 to 1 arrives as itself, others on the nearest one */
    for (unsigned c = 0; c < 1024; c++) in[c] = 3u << 30 | (1023 - c) << 20 | c << 10 | c;
    memcpy(back, in, sizeof in);
    malum_xr_from_rgb10(back, sizeof back, 550, 512, 2 - 1), malum_xr_from_rgb10(back + 512, 256 * 4, 554, 256, 2);
    for (unsigned c = 0; c < 1024; c++) {
        const unsigned near = 384 + (unsigned)(c * 510 / 1023.0 + 0.5), far = 384 + (unsigned)((1023 - c) * 510 / 1023.0 + 0.5);
        CHECK(back[c] == (near << 20 | near << 10 | far));
    }
    for (unsigned k = 0; k <= 510; k++) {
        px = 3u << 30 | (unsigned)(k / 510.0 * 1023 + 0.5);
        malum_xr_from_rgb10(&px, 4, 550, 1, 1);
        CHECK(px >> 20 == 384 + k);
    }
    px = 5;
    malum_xr_from_rgb10(&px, 4, 550, 1, 1);
    CHECK(!px);

    puts(bad ? "FAIL" : "extended-range formats: ok");
    return bad;
}
