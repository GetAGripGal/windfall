/*
 * SPDX-License-Identifier: MIT
 * paco_nak: compiles for Nvidia's GA10x cards with NAK, Mesa's compiler for them. The passes before it are those that
 * NVK, Mesa's Vulkan driver, runs (nvk_shader.c).
 */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "paco_nak.h"
#include "util/ralloc.h"

#ifndef PACO_NO_NAK

#include "nak.h"
#include "nv_device_info.h"

/* NAK wants these from its driver, for fragment shaders and printf */
const struct nak_constant_offset_info nak_const_offsets_base, nak_const_offsets_turing_graphics;

static struct nak_compiler *g_nak;

/* An RTX 3060. The counts matter only for limits, not for the code. */
static const struct nv_device_info k_card = {
   .type = NV_DEVICE_TYPE_DIS,
   .device_id = 0x2503,
   .chipset = 0x176,
   .sm = PACO_SM86,
   .gpc_count = 3,
   .tpc_count = 14,
   .mp_per_tpc = 2,
   .max_warps_per_mp = 16,
   .cls_eng3d = 0xc797,
   .cls_compute = 0xc7c0,
   .sm_smem_sizes_kB = {0, 8, 16, 32, 64, 100},
   .sm_smem_size_count = 6,
   .max_smem_per_wg_kB = 100,
};
const struct nv_device_info *
paco_nak_device(void)
{
   return &k_card;
}

const struct nir_shader_compiler_options *
paco_nak_options(void)
{
   if (!g_nak) {
      g_nak = nak_compiler_create(&k_card);
   }
   return g_nak ? nak_nir_options(g_nak) : NULL;
}

nir_def *
paco_nak_argument(nir_builder *b, unsigned components, unsigned bits, nir_def *offset)
{
   return nir_ldc_nv(b, components, bits, nir_imm_int(b, 0), offset, .align_mul = bits / 8);
}

static nir_def *
lane(nir_builder *b)
{
   return nir_load_subgroup_invocation(b);
}

static bool
lower_simd(nir_builder *b, nir_intrinsic_instr *in, void *data)
{
   (void)data;
   b->cursor = nir_before_instr(&in->instr);
   nir_def *res;
   switch (in->intrinsic) {
   case nir_intrinsic_load_subgroup_size:
      res = nir_imm_intN_t(b, 32, in->def.bit_size);
      break;
   /* by the threads that are there, in a partial threadgroup (lower_partial_groups) */
   case nir_intrinsic_load_subgroup_id:
      res = nir_ushr_imm(b, nir_load_local_invocation_index(b), 5);
      break;
   case nir_intrinsic_load_num_subgroups: {
      nir_def *size = nir_load_workgroup_size(b);
      nir_def *n = nir_imul(b, nir_imul(b, nir_channel(b, size, 0), nir_channel(b, size, 1)), nir_channel(b, size, 2));
      res = nir_ushr_imm(b, nir_iadd_imm(b, n, 31), 5);
      break;
   }
   case nir_intrinsic_shuffle_xor:
      res = nir_shuffle(b, in->src[0].ssa, nir_ixor(b, lane(b), in->src[1].ssa));
      break;
   case nir_intrinsic_shuffle_down:
   case nir_intrinsic_shuffle_up: {
      /* a source lane outside the SIMD-group: the thread keeps its own value */
      const bool down = in->intrinsic == nir_intrinsic_shuffle_down;
      nir_def *l = lane(b), *d = in->src[1].ssa;
      nir_def *from = down ? nir_iadd(b, l, d) : nir_isub(b, l, d);
      nir_def *ok = down ? nir_ult_imm(b, from, 32) : nir_uge(b, l, d);
      res = nir_shuffle(b, in->src[0].ssa, nir_bcsel(b, ok, from, l));
      break;
   }
   case nir_intrinsic_load_num_workgroups:
      res = nir_u2uN(b, paco_nak_argument(b, 3, 32, nir_imm_int(b, offsetof(struct paco_nv_args, groups))), in->def.bit_size);
      break;
   default:
      return false;
   }
   nir_def_replace(&in->def, res);
   return true;
}

void
paco_nak_lower_simd(nir_shader *s)
{
   NIR_PASS(_, s, nir_shader_intrinsics_pass, lower_simd, nir_metadata_control_flow, NULL);
}

static bool
add_first_group(nir_builder *b, nir_intrinsic_instr *in, void *data)
{
   (void)data;
   if (in->intrinsic != nir_intrinsic_load_workgroup_id)
      return false;
   b->cursor = nir_after_instr(&in->instr);
   nir_def *first = paco_nak_argument(b, 3, 32, nir_imm_int(b, offsetof(struct paco_nv_args, first)));
   nir_def *id = nir_iadd(b, &in->def, nir_u2uN(b, nir_trim_vector(b, first, in->def.num_components), in->def.bit_size));
   nir_def_rewrite_uses_after(&in->def, id);
   return true;
}

bool
paco_nak_compile(nir_shader *s, const char *kernel, bool print_nir, bool disasm, struct paco_kernel *out, char *err,
                 size_t errlen)
{
   nak_preprocess_nir(s, g_nak);
   const nir_lower_compute_system_values_options csv = {.lower_local_invocation_index = true};
   NIR_PASS(_, s, nir_lower_compute_system_values, &csv);
   NIR_PASS(_, s, nir_shader_intrinsics_pass, lower_simd, nir_metadata_control_flow, NULL);
   NIR_PASS(_, s, nir_shader_intrinsics_pass, add_first_group, nir_metadata_control_flow, NULL);
   NIR_PASS(_, s, nir_lower_load_const_to_scalar);
   NIR_PASS(_, s, nir_opt_load_store_update_alignments);
   s->info.io_lowered = true;
   nir_validate_shader(s, "paco_nak");
   if (print_nir)
      nir_print_shader(s, stdout);
   struct nak_shader_bin *bin = nak_compile_shader(s, disasm, g_nak, 0, NULL, false);
   ralloc_free(s);
   if (!bin) {
      snprintf(err, errlen, "%s: NAK did not compile the kernel", kernel);
      return false;
   }
   if (disasm && bin->asm_str)
      fputs(bin->asm_str, stdout);
   struct paco_header *h = &out->h;
   h->code_dw = bin->code_size / 4;
   h->num_vgprs = bin->info.num_gprs;
   h->rsrc1 = bin->info.num_control_barriers;
   h->lds_bytes = bin->info.cs.smem_size;
   h->scratch_bytes_per_wave = bin->info.slm_size * NAK_SUBGROUP_SIZE + bin->info.crs_size;
   out->code = malloc(bin->code_size);
   if (out->code)
      memcpy(out->code, bin->code, bin->code_size);
   else
      snprintf(err, errlen, "%s: out of memory", kernel);
   nak_shader_bin_destroy(bin);
   return out->code != NULL;
}

#else /* built without Rust (aco/build.sh) */

const struct nir_shader_compiler_options *
paco_nak_options(void)
{
   return NULL;
}
nir_def *
paco_nak_argument(nir_builder *b, unsigned components, unsigned bits, nir_def *offset)
{
   (void)offset;
   return nir_undef(b, components, bits);
}
void
paco_nak_lower_simd(nir_shader *s)
{
   (void)s;
}
bool
paco_nak_compile(nir_shader *s, const char *kernel, bool print_nir, bool disasm, struct paco_kernel *out, char *err,
                 size_t errlen)
{
   (void)print_nir, (void)disasm, (void)out;
   snprintf(err, errlen, "%s: this build has no compiler for Nvidia cards", kernel);
   ralloc_free(s);
   return false;
}

#endif
