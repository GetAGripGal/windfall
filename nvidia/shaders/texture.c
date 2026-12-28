/* SPDX-License-Identifier: MIT */
/* For generate-metal.sh, which names the card (sm86 or sm120): prints the texture that shared_test.cpp uses, as aco/paco_nv_texture.c lays it out and describes it.
 * Its headers are for a texture at address 0: the test adds the real one. */
#include <stdio.h>
#include <string.h>

#include "paco_compile.h"
#include "paco_texture.h"

static void print_header(const uint32_t h[8], const char *end) {
   printf("    {");
   for (int i = 0; i < 8; i++) printf("0x%08x%s", h[i], i < 7 ? ", " : "}");
   printf("%s\n", end);
}

int main(int argc, char **argv) {
   char err[200] = "";
   struct paco_texture_layout t = {.format = 70 /* rgba8Unorm */, .type = PACO_TEX_2D, .width = 300, .height = 70, .depth = 1, .layers = 1, .levels = 3};
   const struct paco_texture_view v = {.format = t.format, .type = t.type, .levels = t.levels, .layers = 1, .swizzle = {2, 3, 4, 5}};
   const struct paco_sampler s = {.min_linear = 1, .mag_linear = 1, .max_aniso = 1, .lod_max = 15.0f};
   uint32_t h[PACO_NV_MAX_HEADERS][8], entry[8], sampler[8];
   paco_set_gfx(argc > 1 && !strcmp(argv[1], "sm120") ? PACO_SM120 : PACO_SM86);
   const unsigned n = paco_texture_layout(&t, 0, err, sizeof err) ? paco_nv_texture_headers(&t, &v, 0, h) : 0;
   if (!n) {
      fprintf(stderr, "no texture: %s\n", err);
      return 1;
   }
   printf("// A texture of %u x %u texels of 4 bytes\n", t.width, t.height);
   printf("constexpr uint32_t kTextureWidth = %u, kTextureHeight = %u, kTextureBytes = %u;\n", t.width, t.height, (unsigned)t.size);
   printf("struct Plane { uint32_t offset, rowBytes, yLog2, blockLog2; };\nconstexpr Plane kTexturePlanes[] = {\n");
   for (uint32_t l = 0; l < t.levels; l++) {
      const struct paco_plane p = paco_plane(&t, l, 0);
      printf("    {%u, %u, %u, %u},\n", (unsigned)p.offset, p.row_bytes, p.y_log2, p.block_log2);
   }
   printf("};\nconstexpr uint32_t kTextureHeaders[][8] = {\n");
   for (unsigned i = 0; i < n; i++) print_header(h[i], ",");
   printf("};\nconstexpr uint32_t kSamplerHeaders[][8] = { // for unfiltered reads, and a linear one\n");
   paco_nv_fetch_sampler_header(sampler);
   print_header(sampler, ",");
   paco_nv_sampler_header(&s, sampler);
   print_header(sampler, ",");
   paco_nv_texture_entry(&v, 0, entry);
   printf("};\nconstexpr uint32_t kTextureEntry[8] = // in the binding table, for headers that start at place 0\n");
   print_header(entry, ";");
   return 0;
}
