/*
 * paco_compile: AIR kernel -> machine code for one GPU family (paco_compile.c).
 * Not thread-safe: callers compile one kernel at a time.
 */
#ifndef WINDFALL_PACO_COMPILE_H
#define WINDFALL_PACO_COMPILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "paco.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The GPU family to compile for: PACO_GFX8 (the default), PACO_GFX10, PACO_GFX11, PACO_GFX12, PACO_SM86 or PACO_SM120. Once per process, before anything else here. */
void paco_set_gfx(uint32_t gfx);

struct paco_kernel {
   struct paco_header h;
   uint32_t *code; /* h.code_dw dwords, malloc'd */
   bool disasm;    /* print ACO's disassembly to stdout */
   uint32_t private_bytes; /* out: of h.scratch_bytes_per_wave, what private arrays take, not spills */
   uint32_t tg_mask; /* out: [[threadgroup(n)]] buffer arguments the kernel declares */
   /* out: the kernel follows buffer addresses that it finds in memory (argument buffers), and stores through addresses.
    * Buffers it reaches only that way aren't in h.buffer_mask or h.write_mask. */
   bool loads_addresses, stores_addresses;
   bool texture_handles; /* out: and uses textures it finds there, by the handles that the driver gives out */
   /* Nvidia. In: the buffers that will be bound at a multiple of 16 bytes, one bit each; 0 is always right. Out: those for
    * which the code relies on it. */
   uint32_t aligned;
   uint32_t constants; /* the same for a multiple of 64 bytes, at which the card's constant cache can read a buffer */
   bool wide; /* in: a buffer has more than 4 GiB from where it is bound, so offsets need 64 bits */
   /* Nvidia: the kernel's constexpr samplers (paco_nv_sampler_header). Their entries follow the binding table, each of
    * PACO_SAMPLER_BYTES, since only the driver knows their places in the card's table. */
#define PACO_MAX_INLINE_SAMPLERS 32
   uint32_t inline_samplers;
   uint32_t inline_sampler[PACO_MAX_INLINE_SAMPLERS][8];
};

/* Compiles the kernel function 'kernel' of an AIR module for a fixed
 * threadgroup size. tg_len: PACO_MAX_TG_BUFFERS lengths in bytes bound
 * with setThreadgroupMemoryLength:atIndex: (NULL: the sizes the AIR
 * declares). On failure returns false with a reason in err. */
#define PACO_MAX_TG_BUFFERS 31
bool paco_compile(const void *air, size_t air_size, const char *kernel, const unsigned local[3],
                  const uint32_t *tg_len, bool print_nir, bool disasm, struct paco_kernel *out, char *err,
                  size_t errlen);
/* The same for a kernel that calls visible functions its pipeline links (MTLLinkedFunctions; air2nir.h): each
 * one it calls is inlined. */
struct mf_air_linked_function;
bool paco_compile_linked(const void *air, size_t air_size, const char *kernel,
                         const struct mf_air_linked_function *linked, unsigned linked_count, const unsigned local[3],
                         const uint32_t *tg_len, bool print_nir, bool disasm, struct paco_kernel *out, char *err,
                         size_t errlen);
/* The kernel behind copies to, from and between tiled textures (paco_texture.h, paco_plane), for all of which the GPU family
 * is Nvidia's: rows of bytes between two pieces of memory. Buffer 0: the destination, buffer 1: the source, both bound at a
 * multiple of 4 bytes; buffer 2: struct paco_plane_copy. The grid is threads x rows, one threadgroup of local[0] threads high. */
struct paco_plane_copy {
   uint32_t row_bytes, rows, threads, zero; /* threads: the most words that a destination row can touch */
   struct paco_plane_side {
      uint32_t x, y;    /* where the first row starts: x in bytes, y 0 if the memory isn't tiled */
      uint32_t tiling;  /* paco_plane_tiling */
      uint32_t pitch;   /* paco_plane's row_bytes */
   } dst, src;
};
bool paco_compile_plane_copy(const unsigned local[3], bool print_nir, bool disasm, struct paco_kernel *out, char *err, size_t errlen);

void paco_kernel_free(struct paco_kernel *k);

/* Mesa's description of the GPU (for paco_texture.c); false if it has none. */
struct radeon_info;
bool paco_gpu_info(struct radeon_info *info);

#ifdef __cplusplus
}
#endif

#endif
