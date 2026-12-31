/* SPDX-License-Identifier: MIT */
/* Launches of a compiled Metal kernel (paco.h, PACO_SM86 or PACO_SM120) on an Nvidia card. The card starts whole threadgroups only, and
 * up to 65535 of them in y and z, so a grid takes several launches: one for the whole threadgroups in the middle, and more
 * where the last ones are partial. Each has its own block of memory: the launch (QMD), then the kernel's constants. */
#ifndef WINDFALL_PACO_NVIDIA_H
#define WINDFALL_PACO_NVIDIA_H

#include "paco.h"
#include "windfall_nvidia.h"

#include <string.h>

struct paco_nv_grid {
    uint32_t groups[3];  /* in threadgroups, with the partial ones */
    uint32_t partial[3]; /* threads in the last one, 0: it is whole */
    uint32_t local[3];
    uint32_t spread; /* launches of fewer threadgroups than this may go out by warps (paco_nv_spreads); 0: none */
};

static inline uint32_t paco_nv_parts(const struct paco_nv_grid *g, unsigned d) {
    const uint32_t whole = g->groups[d] - !!g->partial[d], most = d ? WF_NV_MAX_GROUPS_YZ : 0xffffffffu;
    return whole / most + !!(whole % most) + !!g->partial[d];
}
/* How many launches: 0 for an empty grid */
static inline uint64_t paco_nv_launches(const struct paco_nv_grid *g) {
    if (!g->groups[0] || !g->groups[1] || !g->groups[2]) return 0;
    return (uint64_t)paco_nv_parts(g, 0) * paco_nv_parts(g, 1) * paco_nv_parts(g, 2);
}
/* Bytes of one launch's block, whose table (buffers only) has tableBytes; blocks are 256-byte aligned. card: paco_header.gfx */
static inline uint32_t paco_nv_block_bytes(uint32_t card, uint32_t tableBytes) {
    return (wf_nv_qmd_dwords(card) * 4u + (uint32_t)sizeof(struct paco_nv_args) + tableBytes + 255u) & ~255u;
}
/* A threadgroup runs on one processor. With few of them, most of the card would do nothing: Metal's matrix products come as
 * 25 threadgroups of 256 threads, for 188 processors. Where the threads of one don't share anything (paco_nak.c, can_spread),
 * each of its warps is launched as a threadgroup of its own, and the kernel works out which one it is. */
static inline int paco_nv_spreads(const struct paco_header *h, const struct paco_nv_grid *g, const struct wf_nv_dispatch *d) {
    const uint64_t groups = (uint64_t)d->groups[0] * d->groups[1] * d->groups[2];
    return (h->user_sgprs & ~PACO_NV_HALVES) > 1 && groups < g->spread && !memcmp(d->local, h->local, sizeof d->local);
}
/* Fills launch `index`'s block, which the card will see at `address`. code: the kernel's address */
static inline void paco_nv_block(void *block, uint64_t address, uint64_t index, const struct paco_header *h, uint64_t code,
                                 const struct paco_nv_grid *g, const void *table, uint32_t tableBytes) {
    struct paco_nv_args a;
    struct wf_nv_dispatch d;
    uint8_t *p = (uint8_t *)block;
    const uint32_t constants = wf_nv_qmd_dwords(h->gfx) * 4u, bytes = paco_nv_block_bytes(h->gfx, tableBytes);
    memset(&a, 0, sizeof a);
    memset(&d, 0, sizeof d);
    for (unsigned i = 0; i < 3; i++) {
        const uint32_t parts = paco_nv_parts(g, i), part = (uint32_t)(index % parts), most = i ? WF_NV_MAX_GROUPS_YZ : 0xffffffffu;
        const uint32_t whole = g->groups[i] - !!g->partial[i];
        index /= parts;
        a.groups[i] = g->groups[i];
        a.grid[i] = g->partial[i] ? whole * g->local[i] + g->partial[i] : g->groups[i] * g->local[i];
        if (g->partial[i] && part == parts - 1) {
            a.first[i] = whole;
            d.groups[i] = 1;
            d.local[i] = g->partial[i];
        } else {
            a.first[i] = part * most;
            d.groups[i] = whole - a.first[i] < most ? whole - a.first[i] : most;
            d.local[i] = g->local[i];
        }
    }
    if (paco_nv_spreads(h, g, &d)) {
        /* Half full, if that makes no more than three or so for each processor (640 for 188, measured): a load then touches
         * fewer cache lines. */
        uint32_t warps = h->user_sgprs & ~PACO_NV_HALVES;
        const uint64_t halves = 2ull * warps * d.groups[0] * d.groups[1] * d.groups[2];
        if (h->user_sgprs & PACO_NV_HALVES && halves <= g->spread * 5ull / 3) warps *= 2;
        a.spread = warps;
        d.groups[0] *= warps; /* fewer than g->spread before */
        d.local[0] = h->local[0] * h->local[1] * h->local[2] / warps, d.local[1] = d.local[2] = 1;
    }
    a.code_end = code + (uint64_t)h->code_dw * 4u;
    d.code = code;
    d.constants = address + constants;
    d.constantBytes = bytes - constants;
    d.registers = h->num_vgprs;
    d.barriers = h->rsrc1;
    d.sharedBytes = h->lds_bytes;
    d.scratchBytes = (h->scratch_bytes_per_wave / 32u + 15u) & ~15u;
    memset(p, 0, bytes);
    wf_nv_qmd(h->gfx, (uint32_t *)(void *)p, &d);
    memcpy(p + constants, &a, sizeof a);
    memcpy(p + constants + sizeof a, table, tableBytes);
}

#endif
