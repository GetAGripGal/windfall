/* SPDX-License-Identifier: MIT */
/* Checks aco/paco_nv_texture.c on the host: the tiled layout that paco_plane_offset describes against the copies of NIL, the
 * library of Mesa's own driver, and the fields of the headers as the card decodes them (clb097tex.h). Run by test.sh. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "paco_compile.h"
#include "paco_texture.h"
#include "util/format/u_formats.h"
#include "nil.h"

static int failures, checks;
#define CHECK(c, ...)                                                                                                  \
   do {                                                                                                                \
      checks++;                                                                                                        \
      if (!(c)) {                                                                                                      \
         failures++;                                                                                                   \
         printf("FAIL %s:%d %s: ", __FILE__, __LINE__, #c);                                                            \
         printf(__VA_ARGS__);                                                                                          \
         printf("\n");                                                                                                 \
      }                                                                                                                \
   } while (0)

static bool blackwell;
static uint32_t mip(uint32_t size, uint32_t level) { return size >> level ? size >> level : 1; }
static uint32_t bits(const uint32_t *d, unsigned lo, unsigned n) {
   return d[lo / 32] >> lo % 32 & (n == 32 ? ~0u : (1u << n) - 1);
}

static const uint32_t formats[] = {1,  10, 11, 12, 13, 14, 20, 22, 23, 24, 25, 30, 32,  33,  34,  53,  54,  55,  60,  62, 63, 64,
                                   65, 70, 71, 72, 73, 74, 80, 81, 90, 91, 92, 93, 94, 103, 104, 105, 110, 112, 113, 114, 115,
                                   123, 124, 125, 250, 252};

static void check_texture(uint32_t format, uint32_t type, uint32_t w, uint32_t h, uint32_t d, uint32_t layers, uint32_t levels) {
   char err[200] = "", what[100];
   snprintf(what, sizeof what, "format %u type %u %ux%ux%u, %u layers, %u levels", format, type, w, h, d, layers, levels);
   struct paco_texture_layout t = {.format = format, .type = type, .width = w, .height = h, .depth = d, .layers = layers,
                                   .levels = levels};
   CHECK(paco_texture_layout(&t, 0, err, sizeof err), "%s: %s", what, err);
   if (!t.size) return;
   /* every byte of every plane, once by NIL and once by paco_plane_offset; no byte twice */
   uint8_t *want = calloc(1, t.size), *got = calloc(1, t.size), *used = calloc(1, t.size);
   uint32_t seed = 1;
   bool twice = false, outside = false;
   const enum nil_gob_type gob = !blackwell || t.bpp > 2 ? NIL_GOB_TYPE_TURING_COLOR2_D
                                 : t.bpp == 2            ? NIL_GOB_TYPE_BLACKWELL16_BIT
                                                         : NIL_GOB_TYPE_BLACKWELL8_BIT;
   for (uint32_t l = 0; l < levels; l++) {
      const uint32_t row = mip(w, l) * t.bpp, rows = mip(h, l), planes = type == PACO_TEX_3D ? mip(d, l) : 1;
      uint8_t *linear = malloc((size_t)row * rows * planes);
      const struct nil_tiling tiling = {gob, 0, t.level[l].y_log2, t.level[l].z_log2};
      CHECK(t.level[l].tiled && !t.level[l].order == !(blackwell && t.bpp < 4), "%s", what);
      for (uint32_t a = 0; a < layers; a++) {
         for (size_t i = 0; i < (size_t)row * rows * planes; i++) linear[i] = (uint8_t)((seed = seed * 1103515245 + 12345) >> 16);
         nil_copy_linear_to_tiled(want + t.level[l].offset + a * t.level[l].slice_bytes, (struct nil_Extent4D_Bytes){row, rows, planes, 1},
                                  linear, row, (size_t)row * rows, (struct nil_Offset4D_Bytes){0}, (struct nil_Extent4D_Bytes){row, rows, planes, 1}, &tiling);
         for (uint32_t z = 0; z < planes; z++) {
            const struct paco_plane p = paco_plane(&t, l, a + z);
            for (uint32_t y = 0; y < rows; y++)
               for (uint32_t x = 0; x < row; x++) {
                  const uint64_t at = paco_plane_offset(&p, x, y);
                  if (at >= t.size) {
                     outside = true;
                     continue;
                  }
                  got[at] = linear[((size_t)z * rows + y) * row + x];
                  twice |= used[at]++ != 0;
               }
         }
      }
      free(linear);
   }
   CHECK(!outside && !twice && !memcmp(want, got, t.size), "%s: not the card's layout%s%s", what, outside ? ", outside" : "", twice ? ", overlaps" : "");
   free(want), free(got), free(used);

   static uint32_t r[PACO_NV_MAX_HEADERS][8];
   const struct paco_texture_view v = {.format = format, .type = type, .levels = levels, .layers = layers, .swizzle = {2, 3, 4, 5}};
   const uint64_t va = 0x2012340000ull;
   CHECK(paco_nv_texture_headers(&t, &v, va, r) == 1 + levels, "%s: headers", what);
   static const uint8_t hw[8] = {0, 4, 1, 5, 0, 3, 8, 2}; /* TEXTURE_TYPE */
   for (uint32_t i = 0; i <= levels; i++) {
      const uint32_t *e = r[i];
      if (i && !e[0]) continue; /* no access as an image */
      if (blackwell) { /* clcb97tex.h, TEXHEAD_V2_BL */
         CHECK((bits(e, 9, 23) << 9 | (uint64_t)bits(e, 32, 25) << 32) == va + (1ull << 37), "%s: address", what);
         CHECK(bits(e, 124, 4) == 3, "%s: header version %u, not block linear", what, bits(e, 124, 4));
         CHECK(bits(e, 67, 3) == t.level[0].y_log2 && bits(e, 70, 3) == t.level[0].z_log2, "%s: blocks", what);
         CHECK(bits(e, 128, 17) == w - 1 && (bits(e, 160, 17)) == h - 1, "%s: size", what);
         CHECK(bits(e, 177, 15) == (type == PACO_TEX_3D ? d : type >= PACO_TEX_CUBE && !i ? layers / 6 : layers) - 1, "%s: depth", what);
         CHECK(bits(e, 150, 4) == (i && (type == PACO_TEX_CUBE || type == PACO_TEX_CUBE_ARRAY) ? 5 : hw[type]), "%s: type %u", what, bits(e, 150, 4));
         CHECK(bits(e, 224, 4) == (i ? i - 1 : 0) && bits(e, 228, 4) == (i ? i - 1 : levels - 1), "%s: levels", what);
         continue;
      }
      CHECK((bits(e, 41, 23) << 9 | (uint64_t)bits(e, 64, 16) << 32) == va + (1ull << 37) /* WF_NV_TILED */, "%s: address", what);
      CHECK(bits(e, 85, 3) == 3, "%s: header version %u, not block linear", what, bits(e, 85, 3));
      CHECK(bits(e, 99, 3) == t.level[0].y_log2 && bits(e, 102, 3) == t.level[0].z_log2, "%s: blocks", what);
      CHECK(bits(e, 128, 16) == w - 1 && bits(e, 160, 16) == h - 1, "%s: size", what);
      CHECK(bits(e, 176, 14) == (type == PACO_TEX_3D ? d : type >= PACO_TEX_CUBE && !i ? layers / 6 : layers) - 1, "%s: depth", what);
      CHECK(bits(e, 151, 4) == (i && (type == PACO_TEX_CUBE || type == PACO_TEX_CUBE_ARRAY) ? 5 : hw[type]), "%s: type %u", what, bits(e, 151, 4));
      CHECK(bits(e, 224, 4) == (i ? i - 1 : 0) && bits(e, 228, 4) == (i ? i - 1 : levels - 1), "%s: levels", what);
   }
}

int main(int argc, char **argv) {
   blackwell = argc > 1 && !strcmp(argv[1], "sm120");
   paco_set_gfx(blackwell ? PACO_SM120 : PACO_SM86);
   for (unsigned i = 0; i < sizeof formats / sizeof *formats; ++i) {
      const uint32_t f = formats[i];
      CHECK(paco_format_bytes(f), "format %u", f);
      check_texture(f, PACO_TEX_1D, 1000, 1, 1, 1, 1);
      check_texture(f, PACO_TEX_1D_ARRAY, 100, 1, 1, 3, 4);
      check_texture(f, PACO_TEX_2D, 1, 1, 1, 1, 1);
      check_texture(f, PACO_TEX_2D, 161, 119, 1, 1, 1);
      check_texture(f, PACO_TEX_2D, 160, 75, 1, 1, 8);
      check_texture(f, PACO_TEX_2D_ARRAY, 100, 60, 1, 5, 7);
      check_texture(f, PACO_TEX_CUBE, 32, 32, 1, 6, 6);
      check_texture(f, PACO_TEX_CUBE_ARRAY, 16, 16, 1, 12, 2);
      check_texture(f, PACO_TEX_3D, 33, 17, 9, 1, 1);
      check_texture(f, PACO_TEX_3D, 64, 32, 16, 1, 7);
   }
   CHECK(!paco_format_bytes(31), "RG8 sRGB, which the card reads wrongly");

   /* on a buffer: rows as the app has them, at the address itself */
   char err[200] = "";
   struct paco_texture_layout t = {.format = 125, .type = PACO_TEX_2D, .width = 100, .height = 10, .depth = 1, .layers = 1, .levels = 1};
   struct paco_texture_view v = {.format = 125, .type = PACO_TEX_2D, .levels = 1, .layers = 1, .swizzle = {2, 3, 4, 5}};
   uint32_t r[PACO_NV_MAX_HEADERS][8];
   CHECK(paco_texture_layout(&t, 4096, err, sizeof err) && t.size == 9 * 4096 + 1600 && !t.level[0].tiled, "%s", err);
   CHECK(paco_nv_texture_headers(&t, &v, 0x2000100300ull, r) == 2, "a texture on a buffer");
   if (blackwell)
      CHECK((bits(r[0], 5, 27) << 5 | (uint64_t)bits(r[0], 32, 25) << 32) == 0x2000100300ull && bits(r[0], 124, 4) == 2 && bits(r[0], 64, 17) == 4096 / 32,
            "pitch linear");
   else
      CHECK((bits(r[0], 37, 27) << 5 | (uint64_t)bits(r[0], 64, 16) << 32) == 0x2000100300ull && bits(r[0], 85, 3) == 2 && bits(r[0], 96, 16) == 4096 / 32,
            "pitch linear");
   struct paco_plane p = paco_plane(&t, 0, 0);
   CHECK(paco_plane_offset(&p, 5, 3) == 3 * 4096 + 5, "rows");
   t.type = PACO_TEX_1D, t.height = 1;
   CHECK(!paco_texture_layout(&t, 4096, err, sizeof err), "a 1D texture on a buffer");

   /* samplers: linear, repeat, mirror, white border, less; then what an all-zero state means */
   uint32_t s[8];
   paco_nv_sampler_header(&(struct paco_sampler){.min_linear = 1, .mag_linear = 1, .mip = 2, .address = {2, 3, 5}, .border = 2, .compare = 1,
                                                 .max_aniso = 16, .lod_min = 1.5f, .lod_max = 1000}, s);
   CHECK(bits(s, 0, 9) == (0 | 1 << 3 | 3 << 6) && bits(s, 9, 4) == (1 | 1 << 1) && bits(s, 20, 3) == 7, "sampler word 0: 0x%x", s[0]);
   CHECK(bits(s, 32, 3) == 2 && bits(s, 36, 2) == 3 && bits(s, 38, 2) == 3, "sampler filters");
   CHECK(bits(s, 64, 12) == 0x180 && bits(s, 76, 12) == 0xfff && s[4] == 0x3f800000 && s[7] == 0x3f800000, "sampler levels and border");
   paco_nv_sampler_header(&(struct paco_sampler){0}, s);
   CHECK(bits(s, 0, 9) == (2 | 2 << 3 | 2 << 6) && bits(s, 32, 3) == 1 && bits(s, 36, 2) == 1 && bits(s, 38, 2) == 1, "the default sampler");
   printf("nv_texture_test: %d of %d checks failed\n", failures, checks);
   return failures != 0;
}
