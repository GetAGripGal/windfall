/* SPDX-License-Identifier: MIT */
/*
 * paco_nv_texture: textures and samplers for Nvidia's GA10x cards, for paco_texture.c.
 *
 * NIL, the library that NVK (Mesa's Vulkan driver) uses, lays the textures out and describes them. The card reads rows of
 * texels only from 2D textures with one level, so those on a buffer are that, and all others have its own tiled layout
 * ("block linear", see paco_texel_offset). Its shaders name a texture and a sampler by their places in two tables in VRAM,
 * of 32-byte entries that are made here.
 */
#include <string.h>

#include "paco_nak.h"
#include "paco_texture.h"

#include "drm-uapi/drm_fourcc.h"
#include "util/format/u_format.h"
#include "util/u_math.h"

#ifndef PACO_NO_NAK

#include "nil.h"
#include "nv_device_info.h"
#include "windfall_nvidia.h"
#include "nvidia/classes/cl9097tex.h"
#include "nvidia/classes/cla097tex.h"

/* Depth textures are only read and compared here, never rendered to, so they can have a color format's layout, which is the
 * one that copies know. */
static enum pipe_format
color_format(enum pipe_format f)
{
   return f == PIPE_FORMAT_Z16_UNORM ? PIPE_FORMAT_R16_UNORM : f == PIPE_FORMAT_Z32_FLOAT ? PIPE_FORMAT_R32_FLOAT : f;
}

bool
paco_nv_format(enum pipe_format format)
{
   return nil_format_supports_texturing(paco_nak_device(), color_format(format));
}

static bool
make_image(const struct paco_texture_layout *t, enum pipe_format format, struct nil_image *image)
{
   const bool linear = !t->level[0].tiled && t->level[0].pitch;
   const struct nil_image_init_info info = {
      .dim = t->type == PACO_TEX_3D                                          ? NIL_IMAGE_DIM_3D
             : t->type == PACO_TEX_1D || t->type == PACO_TEX_1D_ARRAY ? NIL_IMAGE_DIM_1D
                                                                             : NIL_IMAGE_DIM_2D,
      .format = nil_format(color_format(format)),
      .extent_px = {t->width, t->height, t->depth, t->layers},
      .levels = t->levels,
      .samples = 1,
      .usage = NIL_IMAGE_USAGE_UNCOMPRESSED_BIT | (linear ? NIL_IMAGE_USAGE_LINEAR_BIT : 0),
      .modifier = linear ? DRM_FORMAT_MOD_LINEAR : DRM_FORMAT_MOD_INVALID,
      .explicit_row_stride_B = linear ? t->level[0].pitch : 0,
   };
   return nil_image_init(paco_nak_device(), image, &info) == NIL_IMAGE_ERROR_SUCCESS;
}

/* The rest of paco_texture_layout, for a texture that isn't on a buffer */
bool
paco_nv_layout(struct paco_texture_layout *t, enum pipe_format format)
{
   struct nil_image image;
   if (!make_image(t, format, &image))
      return false;
   for (unsigned l = 0; l < t->levels; l++) {
      t->level[l].offset = image.levels[l].offset_B;
      t->level[l].slice_bytes = image.array_stride_B;
      t->level[l].pitch = image.levels[l].row_stride_B;
      t->level[l].tiled = true;
      t->level[l].y_log2 = image.levels[l].tiling.y_log2;
      t->level[l].z_log2 = image.levels[l].tiling.z_log2;
      switch (image.levels[l].tiling.gob_type) {
      case NIL_GOB_TYPE_TURING_COLOR2_D: t->level[l].order = PACO_ORDER_ANY; break;
      case NIL_GOB_TYPE_BLACKWELL16_BIT: t->level[l].order = PACO_ORDER_2; break;
      case NIL_GOB_TYPE_BLACKWELL8_BIT: t->level[l].order = PACO_ORDER_1; break;
      default: return false;
      }
   }
   t->size = image.size_B;
   return true;
}

/* The swizzle of a view: its format's own order is in the entry already */
static enum pipe_swizzle
swizzle(uint8_t mtl, unsigned channel)
{
   static const uint8_t k[6] = {PIPE_SWIZZLE_0, PIPE_SWIZZLE_1, PIPE_SWIZZLE_X, PIPE_SWIZZLE_Y, PIPE_SWIZZLE_Z, PIPE_SWIZZLE_W};
   return mtl < 6 ? k[mtl] : PIPE_SWIZZLE_X + channel;
}

unsigned
paco_nv_texture_headers(const struct paco_texture_layout *t, const struct paco_texture_view *v, uint64_t va,
                        uint32_t headers[PACO_NV_MAX_HEADERS][8])
{
   static const uint8_t k_type[] = {
      [PACO_TEX_1D] = NIL_VIEW_TYPE_1D,     [PACO_TEX_1D_ARRAY] = NIL_VIEW_TYPE_1D_ARRAY,
      [PACO_TEX_2D] = NIL_VIEW_TYPE_2D,     [PACO_TEX_2D_ARRAY] = NIL_VIEW_TYPE_2D_ARRAY,
      [PACO_TEX_CUBE] = NIL_VIEW_TYPE_CUBE, [PACO_TEX_CUBE_ARRAY] = NIL_VIEW_TYPE_CUBE_ARRAY,
      [PACO_TEX_3D] = NIL_VIEW_TYPE_3D,
   };
   const enum pipe_format base = paco_pipe_format(t->format), format = color_format(paco_pipe_format(v->format));
   const bool one_d = v->type == PACO_TEX_1D || v->type == PACO_TEX_1D_ARRAY;
   struct nil_image image;
   if (!paco_view_fits(t, v) || !paco_nv_format(format) || one_d != (t->type == PACO_TEX_1D || t->type == PACO_TEX_1D_ARRAY) ||
       (!t->level[0].tiled && v->type != PACO_TEX_2D) || !make_image(t, base, &image))
      return 0;
   if (t->level[0].tiled)
      va += WF_NV_TILED;
   struct nil_view view = {
      .view_type = k_type[v->type],
      .access = NIL_VIEW_ACCESS_TEXTURE,
      .format = nil_format(format),
      .base_level = v->first_level,
      .num_levels = v->levels,
      .base_array_layer = v->first_layer,
      .array_len = v->layers,
      .min_lod_clamp = v->first_level,
   };
   for (unsigned i = 0; i < 4; i++)
      view.swizzle[i] = swizzle(v->swizzle[i], i);
   struct nil_descriptor d = nil_image_view_descriptor(paco_nak_device(), &image, &view, va);
   memcpy(headers[0], d.bits, sizeof(d.bits));
   /* Unfiltered access as an image: one level each, and no swizzle. All zeros where the format can't do that: such an
    * entry reads as zeros and ignores writes. */
   view.access = NIL_VIEW_ACCESS_STORAGE;
   view.num_levels = 1;
   if (v->type == PACO_TEX_CUBE || v->type == PACO_TEX_CUBE_ARRAY)
      view.view_type = NIL_VIEW_TYPE_2D_ARRAY;
   for (unsigned i = 0; i < 4; i++)
      view.swizzle[i] = PIPE_SWIZZLE_X + i;
   for (unsigned l = 0; l < v->levels; l++) {
      memset(headers[1 + l], 0, sizeof(headers[0]));
      if (!nil_format_supports_storage(paco_nak_device(), format))
         continue;
      view.base_level = v->first_level + l;
      view.min_lod_clamp = view.base_level;
      d = nil_image_view_descriptor(paco_nak_device(), &image, &view, va);
      memcpy(headers[1 + l], d.bits, sizeof(d.bits));
   }
   return 1 + v->levels;
}

#define FIELD_LO(f) (0 ? f)
#define FIELD_HI(f) (1 ? f)
#define SET(w, F, v) (h[w] |= ((uint32_t)(v) & BITFIELD_MASK(FIELD_HI(F) - FIELD_LO(F) + 1)) << FIELD_LO(F))

/* As NVK's nvk_sampler_get_header */
void
paco_nv_sampler_header(const struct paco_sampler *s, uint32_t h[8])
{
   /* MTLSamplerAddressMode: clamp to edge, mirror clamp to edge, repeat, mirror repeat, clamp to zero, to border */
   static const uint8_t wrap[6] = {
      NV9097_TEXSAMP0_ADDRESS_U_CLAMP_TO_EDGE, NV9097_TEXSAMP0_ADDRESS_U_MIRROR_ONCE_CLAMP_TO_EDGE,
      NV9097_TEXSAMP0_ADDRESS_U_WRAP,          NV9097_TEXSAMP0_ADDRESS_U_MIRROR,
      NV9097_TEXSAMP0_ADDRESS_U_BORDER,        NV9097_TEXSAMP0_ADDRESS_U_BORDER,
   };
   const unsigned aniso = s->max_aniso;
   memset(h, 0, 8 * sizeof(*h));
   SET(0, NV9097_TEXSAMP0_ADDRESS_U, wrap[s->address[0] < 6 ? s->address[0] : 0]);
   SET(0, NV9097_TEXSAMP0_ADDRESS_V, wrap[s->address[1] < 6 ? s->address[1] : 0]);
   SET(0, NV9097_TEXSAMP0_ADDRESS_P, wrap[s->address[2] < 6 ? s->address[2] : 0]);
   if (s->compare) {
      SET(0, NV9097_TEXSAMP0_DEPTH_COMPARE, 1);
      SET(0, NV9097_TEXSAMP0_DEPTH_COMPARE_FUNC, s->compare); /* the card numbers them as MTLCompareFunction does */
   }
   SET(0, NV9097_TEXSAMP0_S_R_G_B_CONVERSION, 1);
   SET(0, NV9097_TEXSAMP0_FONT_FILTER_WIDTH, NV9097_TEXSAMP0_FONT_FILTER_WIDTH_SIZE_2);
   SET(0, NV9097_TEXSAMP0_FONT_FILTER_HEIGHT, NV9097_TEXSAMP0_FONT_FILTER_HEIGHT_SIZE_2);
   if (aniso > 1)
      SET(0, NV9097_TEXSAMP0_MAX_ANISOTROPY, aniso >= 16 ? 7 : aniso >= 12 ? 6 : aniso / 2);
   SET(1, NV9097_TEXSAMP1_MAG_FILTER, s->mag_linear ? NV9097_TEXSAMP1_MAG_FILTER_MAG_LINEAR : NV9097_TEXSAMP1_MAG_FILTER_MAG_POINT);
   SET(1, NV9097_TEXSAMP1_MIN_FILTER,
       !s->min_linear ? NV9097_TEXSAMP1_MIN_FILTER_MIN_POINT
       : aniso > 1    ? NV9097_TEXSAMP1_MIN_FILTER_MIN_ANISO
                      : NV9097_TEXSAMP1_MIN_FILTER_MIN_LINEAR);
   SET(1, NV9097_TEXSAMP1_MIP_FILTER, s->mip == 2   ? NV9097_TEXSAMP1_MIP_FILTER_MIP_LINEAR
                                      : s->mip == 1 ? NV9097_TEXSAMP1_MIP_FILTER_MIP_POINT
                                                    : NV9097_TEXSAMP1_MIP_FILTER_MIP_NONE);
   SET(1, NVA097_TEXSAMP1_CUBEMAP_INTERFACE_FILTERING, NVA097_TEXSAMP1_CUBEMAP_INTERFACE_FILTERING_AUTO_SPAN_SEAM);
   if (s->unnormalized)
      SET(1, NVA097_TEXSAMP1_FLOAT_COORD_NORMALIZATION, NVA097_TEXSAMP1_FLOAT_COORD_NORMALIZATION_FORCE_UNNORMALIZED_COORDS);
   SET(1, NV9097_TEXSAMP1_TRILIN_OPT, aniso >= 12 ? 0 : aniso >= 4 ? 6 : aniso >= 2 ? 4 : 0);
   const float most = 4095.0f / 256.0f;
   SET(2, NV9097_TEXSAMP2_MIN_LOD_CLAMP, CLAMP(s->lod_min, 0.0f, most) * 256.0f);
   SET(2, NV9097_TEXSAMP2_MAX_LOD_CLAMP, CLAMP(s->lod_max, 0.0f, most) * 256.0f);
   /* MTLSamplerBorderColor: transparent black, opaque black, opaque white. Clamp to zero has none. */
   const bool border = s->address[0] == 5 || s->address[1] == 5 || s->address[2] == 5;
   if (border && s->border == 2) {
      SET(2, NV9097_TEXSAMP2_S_R_G_B_BORDER_COLOR_R, 255);
      SET(3, NV9097_TEXSAMP3_S_R_G_B_BORDER_COLOR_G, 255);
      SET(3, NV9097_TEXSAMP3_S_R_G_B_BORDER_COLOR_B, 255);
      h[4] = h[5] = h[6] = fui(1.0f);
   }
   if (border && (s->border == 1 || s->border == 2))
      h[7] = fui(1.0f);
}

/* What unfiltered reads go through (NVK's nvk_txf_sampler_header) */
void
paco_nv_fetch_sampler_header(uint32_t h[8])
{
   const struct paco_sampler s = {.mip = 1, .address = {4, 4, 4}, .unnormalized = 1, .lod_max = 16.0f};
   paco_nv_sampler_header(&s, h);
}

#else /* built without Rust (aco/build.sh) */

bool
paco_nv_format(enum pipe_format format)
{
   (void)format;
   return false;
}
bool
paco_nv_layout(struct paco_texture_layout *t, enum pipe_format format)
{
   (void)t, (void)format;
   return false;
}
unsigned
paco_nv_texture_headers(const struct paco_texture_layout *t, const struct paco_texture_view *v, uint64_t va,
                        uint32_t headers[PACO_NV_MAX_HEADERS][8])
{
   (void)t, (void)v, (void)va, (void)headers;
   return 0;
}
void
paco_nv_sampler_header(const struct paco_sampler *s, uint32_t h[8])
{
   (void)s;
   memset(h, 0, 8 * sizeof(*h));
}
void
paco_nv_fetch_sampler_header(uint32_t h[8])
{
   memset(h, 0, 8 * sizeof(*h));
}

#endif
