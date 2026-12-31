// SPDX-License-Identifier: MIT
/* Small pieces of VRAM out of larger blocks. The driver has 4096 blocks (WF_MAX_BLOCKS) for every program together, of 64 KiB at least,
 * and a scene with a thousand meshes has two acceleration structures for each while it changes, both with a head and a body.
 * No Metal and no kernel calls, so that test_parts.c runs it anywhere. Callers hold a lock. */
#pragma once
#include <stdlib.h>
#include "windfall_blocks.h"

enum { WF_PART_ALIGN = 256 }; /* more than a ray tracing unit asks for */
struct wf_part_block {
    struct wf_part_block *next;
    uint64_t offset, size, most; /* most: no free piece is larger; an upper bound */
    int high;
    uint32_t count;
    struct wf_block parts[WF_MAX_BLOCKS];
};
struct wf_parts {
    struct wf_part_block *first;
    uint64_t block; /* bytes that a new block gets */
    int prefer_high;
    int (*alloc)(uint64_t size, int prefer_high, uint64_t *offset, int *high);
    void (*free)(uint64_t offset, uint64_t size);
};

/* The part's block, or NULL without memory. A size that is a large part of a block is for the caller to give a block of its own. */
static struct wf_part_block *wf_parts_alloc(struct wf_parts *p, uint64_t size, uint64_t *offset) {
    size = (size + WF_PART_ALIGN - 1) & ~(uint64_t)(WF_PART_ALIGN - 1);
    if (!size || size > p->block) return NULL;
    for (struct wf_part_block *b = p->first; b; b = b->next) {
        if (size > b->most || b->count == WF_MAX_BLOCKS) continue;
        if (wf_blocks_alloc(b->parts, &b->count, b, size, b->offset, b->offset + b->size, 0, offset)) return b;
        b->most = size - 1;
    }
    struct wf_part_block *b = (struct wf_part_block *)malloc(sizeof *b);
    if (!b) return NULL;
    if (!p->alloc(p->block, p->prefer_high, &b->offset, &b->high)) {
        free(b);
        return NULL;
    }
    b->size = b->most = p->block;
    b->count = 0;
    b->next = p->first;
    p->first = b;
    return wf_blocks_alloc(b->parts, &b->count, b, size, b->offset, b->offset + b->size, 0, offset) ? b : NULL;
}
/* An empty block goes back, unless it's the only one: the next frame's structures need it again. */
static void wf_parts_free(struct wf_parts *p, struct wf_part_block *b, uint64_t offset) {
    wf_blocks_free(b->parts, &b->count, b, offset, 0);
    b->most = b->size;
    if (b->count || (p->first == b && !b->next)) return;
    struct wf_part_block **at = &p->first;
    while (*at != b) at = &(*at)->next;
    *at = b->next;
    p->free(b->offset, b->size);
    free(b);
}
