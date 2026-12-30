/* SPDX-License-Identifier: MIT */
/* Textures that the renderer keeps after their last use. Core Animation makes a new texture for each layer's picture in app
 * memory in every frame, and drops it after the frame: a scrolling list sent 30 rows of 0.5 MB a frame, though a row or two were
 * new. The desktop plug-in finds the same picture here by its contents and takes over its ID. An ID is either here or a texture's.
 * With MG_CAP_KEEP. The includer locks. */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "malum_texel_hash.h"

#define KEPT_MAX 512u          /* pictures */
#define KEPT_BYTES (192u << 20)
#define KEPT_FRAMES 300u       /* presents that one stays without a use */

struct kept_key {
    uint64_t hash[2];
    uint32_t w, h, fmt, pitch, sw, len;
};
struct kept {
    struct { struct kept_key key; uint64_t id; uint32_t at; } e[KEPT_MAX]; /* id 0: free */
    uint64_t bytes, next;
    uint32_t n, now; /* now: counts presents */
};

/* Two hashes of the contents, from 64 lanes: one pass, twice as fast as malum_texel_hash */
static void kept_hash(const void *p, size_t n, uint64_t hash[2]) {
    typedef uint32_t lanes __attribute__((vector_size(16)));
    lanes h[16], w[16];
    for (uint32_t i = 0; i < 16; i++) h[i] = (lanes){4 * i + 1, 4 * i + 2, 4 * i + 3, 4 * i + 4} * 0x9e3779b9u;
    const uint8_t *b = (const uint8_t *)p;
    size_t at = 0;
    for (; at + sizeof w <= n; at += sizeof w) {
        for (int i = 0; i < 4; i++) __builtin_prefetch(b + at + 1024 + 64 * i);
        __builtin_memcpy(w, b + at, sizeof w);
        for (int i = 0; i < 16; i++) {
            h[i] = (h[i] ^ w[i]) * 0x85ebca6bu;
            h[i] ^= h[i] >> 15;
        }
    }
    const uint64_t rest = malum_texel_hash(b + at, n - at);
    hash[0] = malum_texel_hash(h, sizeof h) ^ rest;
    for (int i = 0; i < 16; i++) h[i] = (h[i] ^ (uint32_t)i) * 0xc2b2ae35u; /* another order of the same lanes */
    hash[1] = (malum_texel_hash(h, sizeof h) + rest) * 0xff51afd7ed558ccdull ^ n;
}

static int kept_same(const struct kept_key *a, const struct kept_key *b) {
    return a->hash[0] == b->hash[0] && a->hash[1] == b->hash[1] && a->w == b->w && a->h == b->h && a->fmt == b->fmt &&
           a->pitch == b->pitch && a->sw == b->sw && a->len == b->len;
}
/* never a pointer, which other textures have as their ID, and room for MG_LEVELS below it */
static uint64_t kept_new_id(struct kept *k) { return 1ull << 62 | ++k->next << 5; }

static uint64_t kept_out(struct kept *k, uint32_t i) {
    const uint64_t id = k->e[i].id;
    k->e[i].id = 0;
    k->bytes -= k->e[i].key.len;
    k->n--;
    return id;
}
/* the ID of a texture with these contents, which is the caller's from now on; or 0 */
static uint64_t kept_take(struct kept *k, const struct kept_key *key) {
    for (uint32_t i = 0, seen = 0; i < KEPT_MAX && seen < k->n; i++) {
        if (!k->e[i].id) continue;
        seen++;
        if (kept_same(&k->e[i].key, key)) return kept_out(k, i);
    }
    return 0;
}
/* The ID that must go: one too old, or the oldest if there is no room for `more` bytes; or 0. Until it says 0. */
static uint64_t kept_drop(struct kept *k, size_t more) {
    uint32_t old = KEPT_MAX;
    for (uint32_t i = 0; i < KEPT_MAX; i++)
        if (k->e[i].id && (old == KEPT_MAX || k->now - k->e[i].at > k->now - k->e[old].at)) old = i;
    if (old == KEPT_MAX) return 0;
    if (k->now - k->e[old].at <= KEPT_FRAMES && k->bytes + more <= KEPT_BYTES && (!more || k->n < KEPT_MAX)) return 0;
    return kept_out(k, old);
}
/* A texture goes, its picture stays. After kept_drop() said 0 for its bytes. 0: there is no room for it. */
static int kept_put(struct kept *k, const struct kept_key *key, uint64_t id) {
    if (!id || key->len > KEPT_BYTES) return 0;
    for (uint32_t i = 0; i < KEPT_MAX; i++)
        if (!k->e[i].id) {
            k->e[i].key = *key, k->e[i].id = id, k->e[i].at = k->now;
            k->bytes += key->len;
            k->n++;
            return 1;
        }
    return 0;
}
/* a new renderer has none of them */
static void kept_forget(struct kept *k) {
    for (uint32_t i = 0; i < KEPT_MAX; i++) k->e[i].id = 0;
    k->bytes = 0, k->n = 0;
}
