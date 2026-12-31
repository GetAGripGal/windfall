/*
 * SPDX-License-Identifier: MIT
 * What the builders of acceleration structures have in common (malum_rays.h, and metal/rays.h for Nvidia's ray tracing cores): a
 * binary hierarchy split by the surface area heuristic in bins, with threads for the large ones, and Metal's vertex formats.
 * Whoever includes this has declared struct air_rays_node and AIR_RAYS_LEVELS, _IS_LEAF, _NO_CHILD and _COUNT_BITS before.
 */
#ifndef MALUM_RAYS_TREE_H
#define MALUM_RAYS_TREE_H
#include <float.h>
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

struct rays_box { float lo[3], hi[3]; };
struct rays_ref { struct rays_box b; uint32_t prim; };

static const struct rays_box rays_nothing = {{FLT_MAX, FLT_MAX, FLT_MAX}, {-FLT_MAX, -FLT_MAX, -FLT_MAX}};
static inline void rays_grow(struct rays_box *b, const struct rays_box *by) {
    for (int k = 0; k < 3; k++) {
        b->lo[k] = by->lo[k] < b->lo[k] ? by->lo[k] : b->lo[k]; /* without a jump, which would be guessed wrong */
        b->hi[k] = by->hi[k] > b->hi[k] ? by->hi[k] : b->hi[k];
    }
}
static inline void rays_grow_point(struct rays_box *b, const float *p) {
    rays_grow(b, &(struct rays_box){{p[0], p[1], p[2]}, {p[0], p[1], p[2]}});
}
static inline float rays_area(const struct rays_box *b) {
    const float x = b->hi[0] - b->lo[0], y = b->hi[1] - b->lo[1], z = b->hi[2] - b->lo[2];
    return x < 0 ? 0 : x * y + y * z + z * x;
}
static inline float rays_middle(const struct rays_ref *r, int axis) { return r->b.lo[axis] * 0.5f + r->b.hi[axis] * 0.5f; }

/* Four floats at a time. A ref's box is read as two of these, each with a number more than it needs in the last place. */
typedef float rays_v __attribute__((vector_size(16)));
typedef int32_t rays_i __attribute__((vector_size(16)));
struct rays_wide { rays_v lo, hi; };
static const struct rays_wide rays_wide_nothing = {{FLT_MAX, FLT_MAX, FLT_MAX, FLT_MAX}, {-FLT_MAX, -FLT_MAX, -FLT_MAX, -FLT_MAX}};
static inline rays_v rays_pick(rays_i which, rays_v a, rays_v b) { return (rays_v)((which & (rays_i)a) | (~which & (rays_i)b)); }
static inline void rays_wide_grow(struct rays_wide *b, rays_v lo, rays_v hi) {
    b->lo = rays_pick((rays_i)(lo < b->lo), lo, b->lo), b->hi = rays_pick((rays_i)(hi > b->hi), hi, b->hi);
}
static inline struct rays_wide rays_load(const struct rays_ref *r) {
    struct rays_wide w;
    memcpy(&w.lo, r->b.lo, 16), memcpy(&w.hi, r->b.hi, 16);
    return w;
}
static inline float rays_wide_area(const struct rays_wide *b) {
    const rays_v d = b->hi - b->lo;
    return d[0] < 0 ? 0 : d[0] * d[1] + d[1] * d[2] + d[2] * d[0];
}

/* work on [0, n) in even parts, each in a thread of its own; the caller's thread does the last one */
enum { RAYS_PARTS = 16 };
struct rays_part {
    void (*work)(void *with, int part, uint32_t from, uint32_t to);
    void *with;
    int part;
    uint32_t from, to;
};
static void *rays_part(void *arg) {
    const struct rays_part *p = (const struct rays_part *)arg;
    p->work(p->with, p->part, p->from, p->to);
    return NULL;
}
static void rays_parts(uint32_t n, int parts, void (*work)(void *, int, uint32_t, uint32_t), void *with) {
    struct rays_part p[RAYS_PARTS];
    pthread_t t[RAYS_PARTS];
    int started[RAYS_PARTS] = {0};
    for (int i = 0; i < parts; i++) {
        p[i] = (struct rays_part){work, with, i, (uint32_t)((uint64_t)n * (uint32_t)i / (uint32_t)parts),
                                  (uint32_t)((uint64_t)n * (uint32_t)(i + 1) / (uint32_t)parts)};
        started[i] = i < parts - 1 && !pthread_create(&t[i], NULL, rays_part, &p[i]);
        if (!started[i]) rays_part(&p[i]);
    }
    for (int i = 0; i < parts; i++)
        if (started[i]) pthread_join(t[i], NULL);
}

struct rays_build {
    struct rays_ref *refs;
    struct air_rays_node *nodes; /* one fewer than refs: a range's node is where the range starts, or right after its parent */
    uint32_t leaf;               /* primitives in one; 1 for instances, whose leaves are their numbers */
};
struct rays_task {
    struct rays_build *w;
    uint32_t first, count, node, parent;
    int level, threads;
};

/* how many leaves of a range, split in halves, are still too many for the levels left */
static inline int rays_halves(uint32_t count, uint32_t leaf) {
    int n = 0;
    for (uint64_t room = leaf; room < count; room *= 2) n++;
    return n;
}

static int rays_by_middle(const struct rays_ref *a, float middle, const struct rays_ref *b, float other) {
    return middle != other ? middle < other : a->prim < b->prim;
}
/* the refs in two halves by the middles along an axis, as nth_element does it; equal middles go by number, so it always ends */
static void rays_halve(struct rays_ref *r, uint32_t n, uint32_t at, int axis) {
    int64_t lo = 0, hi = (int64_t)n - 1;
    while (lo < hi) {
        const struct rays_ref p = r[lo + (hi - lo) / 2];
        const float pm = rays_middle(&p, axis);
        int64_t i = lo, j = hi;
        while (i <= j) {
            while (rays_by_middle(&r[i], rays_middle(&r[i], axis), &p, pm)) i++;
            while (rays_by_middle(&p, pm, &r[j], rays_middle(&r[j], axis))) j--;
            if (i <= j) {
                const struct rays_ref t = r[i];
                r[i++] = r[j], r[j--] = t;
            }
        }
        if ((int64_t)at <= j) hi = j;
        else if ((int64_t)at >= i) lo = i;
        else break;
    }
}

#define RAYS_BINS 16
struct rays_bin { struct rays_wide b; uint32_t count; };
static const rays_v rays_halved = {0.5f, 0.5f, 0.5f, 0};
struct rays_look { /* at a range: first how large it is, then what is in each bin of each axis */
    const struct rays_ref *r;
    struct rays_wide all[RAYS_PARTS], mid[RAYS_PARTS];
    rays_v lo, scale; /* 0: not along this axis */
    int count; /* of bins */
    struct rays_bin (*bins)[3][RAYS_BINS]; /* of each part */
};
static void rays_look_size(void *with, int part, uint32_t from, uint32_t to) {
    struct rays_look *l = (struct rays_look *)with;
    struct rays_wide all = rays_wide_nothing, mid = rays_wide_nothing;
    for (uint32_t i = from; i < to; i++) {
        const struct rays_wide b = rays_load(&l->r[i]);
        const rays_v m = b.lo * rays_halved + b.hi * rays_halved;
        rays_wide_grow(&all, b.lo, b.hi);
        rays_wide_grow(&mid, m, m);
    }
    l->all[part] = all, l->mid[part] = mid;
}
static void rays_look_bins(void *with, int part, uint32_t from, uint32_t to) {
    struct rays_look *l = (struct rays_look *)with;
    struct rays_bin (*bins)[RAYS_BINS] = l->bins[part];
    for (int k = 0; k < 3; k++)
        for (int i = 0; i < l->count; i++) bins[k][i] = (struct rays_bin){rays_wide_nothing, 0};
    for (uint32_t i = from; i < to; i++) {
        const struct rays_wide b = rays_load(&l->r[i]);
        const rays_i at = __builtin_convertvector((b.lo * rays_halved + b.hi * rays_halved - l->lo) * l->scale, rays_i);
        for (int k = 0; k < 3; k++) { /* all in the first bin of an axis that isn't one */
            struct rays_bin *in = &bins[k][at[k] > l->count - 1 ? l->count - 1 : at[k]];
            in->count++;
            rays_wide_grow(&in->b, b.lo, b.hi);
        }
    }
}
/* where to split a range: how many of its refs go left (they are moved there), or 0 for a leaf */
static uint32_t rays_split(struct rays_build *w, struct rays_ref *r, uint32_t n, int levels_left, int threads) {
    if (n <= 1) return 0;
    if (n == 2 && w->leaf < 2) return 1;
    const int parts = n < 20000 || threads < 2 ? 1 : threads < RAYS_PARTS ? threads : RAYS_PARTS;
    struct rays_look look;
    look.r = r;
    rays_parts(n, parts, rays_look_size, &look);
    struct rays_wide all = look.all[0], mid = look.mid[0];
    for (int i = 1; i < parts; i++) rays_wide_grow(&all, look.all[i].lo, look.all[i].hi), rays_wide_grow(&mid, look.mid[i].lo, look.mid[i].hi);
    int widest = 0;
    for (int k = 1; k < 3; k++)
        if (mid.hi[k] - mid.lo[k] > mid.hi[widest] - mid.lo[widest]) widest = k;
    const int may_leaf = n <= w->leaf;
    /* the halves must fit below: near the last level only an even split does */
    if (rays_halves(n, w->leaf) >= levels_left || !(mid.hi[widest] > mid.lo[widest])) {
        if (may_leaf) return 0;
        rays_halve(r, n, n / 2, widest);
        return n / 2;
    }
    const float whole = rays_wide_area(&all);
    float best = may_leaf ? whole * (float)n : INFINITY; /* a node costs as much as a primitive */
    int axis = -1, bin = 0;
    struct rays_bin one[1][3][RAYS_BINS], (*many)[3][RAYS_BINS] = NULL;
    if (parts > 1) many = (struct rays_bin(*)[3][RAYS_BINS])malloc((size_t)parts * sizeof *many);
    look.bins = many ? many : one;
    const int most_bins = n < RAYS_BINS / 2 ? 2 * (int)n : RAYS_BINS;
    look.count = most_bins;
    look.lo = mid.lo;
    look.scale = (rays_v){0, 0, 0, 0};
    for (int k = 0; k < 3; k++) {
        const float width = mid.hi[k] - mid.lo[k], scale = (float)most_bins / width;
        look.scale[k] = width > 0 && isfinite(scale) ? scale : 0;
    }
    rays_parts(n, many ? parts : 1, rays_look_bins, &look);
    for (int p = 1; many && p < parts; p++)
        for (int k = 0; k < 3; k++)
            for (int i = 0; i < RAYS_BINS; i++) rays_wide_grow(&many[0][k][i].b, many[p][k][i].b.lo, many[p][k][i].b.hi), many[0][k][i].count += many[p][k][i].count;
    struct rays_bin (*const sum)[RAYS_BINS] = many ? many[0] : one[0];
    for (int k = 0; k < 3; k++) {
        if (!(look.scale[k] > 0)) continue;
        const struct rays_bin *const bins = sum[k];
        float from_right[RAYS_BINS]; /* areas */
        struct rays_wide right = rays_wide_nothing, left = rays_wide_nothing;
        for (int i = most_bins - 1; i > 0; i--) {
            rays_wide_grow(&right, bins[i].b.lo, bins[i].b.hi);
            from_right[i] = rays_wide_area(&right);
        }
        uint32_t on_left = 0;
        for (int i = 0; i < most_bins - 1; i++) {
            if (!bins[i].count) continue; /* the same halves as before it */
            rays_wide_grow(&left, bins[i].b.lo, bins[i].b.hi);
            on_left += bins[i].count;
            if (on_left == n) break;
            const float cost = whole + rays_wide_area(&left) * (float)on_left + from_right[i + 1] * (float)(n - on_left);
            if (cost < best) best = cost, axis = k, bin = i;
        }
    }
    free(many);
    if (axis < 0) {
        if (may_leaf) return 0;
        rays_halve(r, n, n / 2, widest);
        return n / 2;
    }
    const float scale = look.scale[axis], start = mid.lo[axis];
    uint32_t left = 0;
    for (uint32_t i = 0; i < n; i++) {
        int b = (int)((rays_middle(&r[i], axis) - start) * scale);
        if (b > most_bins - 1) b = most_bins - 1;
        if (b <= bin) {
            const struct rays_ref t = r[i];
            r[i] = r[left], r[left++] = t;
        }
    }
    const uint32_t most = left > n - left ? left : n - left;
    if (rays_halves(most, w->leaf) > levels_left - 1) { /* too uneven for the levels below */
        rays_halve(r, n, n / 2, axis);
        return n / 2;
    }
    return left;
}

static struct rays_box rays_bounds(const struct rays_ref *r, uint32_t n) {
    struct rays_wide w = rays_wide_nothing;
    for (uint32_t i = 0; i < n; i++) {
        const struct rays_wide b = rays_load(&r[i]);
        rays_wide_grow(&w, b.lo, b.hi);
    }
    struct rays_box b;
    memcpy(b.lo, &w.lo, 12), memcpy(b.hi, &w.hi, 12);
    return b;
}

/* a range that is more than a leaf, or the root: its node, then its children */
static void *rays_range(void *arg) {
    struct rays_task t = *(struct rays_task *)arg;
    struct rays_build *w = t.w;
    struct rays_ref *r = w->refs + t.first;
    struct air_rays_node *n = &w->nodes[t.node];
    /* the root is never a leaf: with one's worth of primitives they are its first child */
    uint32_t left = rays_split(w, r, t.count, AIR_RAYS_LEVELS - t.level, t.threads);
    if (!left) left = t.count;
    const uint32_t first[2] = {t.first, t.first + left}, count[2] = {left, t.count - left};
    struct rays_task below[2];
    int go[2] = {0, 0};
    n->parent = t.parent;
    n->pad = 0;
    for (int c = 0; c < 2; c++) {
        const struct rays_box b = rays_bounds(w->refs + first[c], count[c]);
        memcpy(c ? n->lo1 : n->lo0, b.lo, 12);
        memcpy(c ? n->hi1 : n->hi0, b.hi, 12);
        uint32_t *child = c ? &n->child1 : &n->child0;
        if (!count[c]) {
            *child = AIR_RAYS_NO_CHILD;
            continue;
        }
        const int leaf = count[c] == 1 || (count[c] <= w->leaf && !rays_split(w, w->refs + first[c], count[c], AIR_RAYS_LEVELS - t.level - 1, 1));
        if (leaf) {
            *child = AIR_RAYS_IS_LEAF | (w->leaf == 1 ? w->refs[first[c]].prim : first[c] << AIR_RAYS_COUNT_BITS | count[c]);
            continue;
        }
        *child = c ? t.node + left : t.node + 1; /* the first child's range has at most left - 1 nodes */
        below[c] = (struct rays_task){w, first[c], count[c], *child, t.node, t.level + 1, t.threads / 2};
        go[c] = 1;
    }
    pthread_t other;
    int started = go[0] && go[1] && t.threads > 1 && t.count > 1500 && !pthread_create(&other, NULL, rays_range, &below[1]);
    if (go[0]) rays_range(&below[0]);
    if (started) pthread_join(other, NULL);
    else if (go[1]) rays_range(&below[1]);
    return NULL;
}

/* the nodes that are used, moved together in the order they are found: parents come before children */
static uint32_t rays_pack(struct air_rays_node *to, const struct air_rays_node *from) {
    struct { uint32_t at, parent; int side; } stack[2 * AIR_RAYS_LEVELS + 2];
    int depth = 0;
    uint32_t n = 0;
    stack[depth].at = 0, stack[depth].parent = 0, stack[depth++].side = -1;
    while (depth) {
        depth--;
        const uint32_t at = stack[depth].at, parent = stack[depth].parent;
        const int side = stack[depth].side;
        to[n] = from[at];
        to[n].parent = parent;
        if (side == 0) to[parent].child0 = n;
        if (side == 1) to[parent].child1 = n;
        for (int c = 1; c >= 0; c--) {
            const uint32_t child = c ? from[at].child1 : from[at].child0;
            if (child & AIR_RAYS_IS_LEAF) continue;
            stack[depth].at = child, stack[depth].parent = n, stack[depth++].side = c;
        }
        n++;
    }
    return n;
}

static int rays_threads(uint32_t count) {
    return count < 3000 ? 1 : 8;
}
/* the hierarchy over the refs, reordered; its nodes' number, 0 when out of memory */
__attribute__((unused)) static uint32_t rays_hierarchy(struct rays_ref *refs, uint32_t count, uint32_t leaf, struct air_rays_node **out) {
    const size_t most = count > 2 ? count : 2;
    struct air_rays_node *loose = malloc(most * sizeof *loose), *nodes = malloc(most * sizeof *nodes);
    if (loose && nodes) {
        struct rays_build w = {refs, loose, leaf};
        struct rays_task t = {&w, 0, count, 0, 0, 1, rays_threads(count)};
        rays_range(&t);
        const uint32_t n = rays_pack(nodes, loose);
        free(loose);
        *out = nodes;
        return n;
    }
    free(loose);
    free(nodes);
    return 0;
}

/* ---- what it is built from ---- */
enum { RAYS_FLOAT, RAYS_HALF, RAYS_SNORM16, RAYS_UNORM16, RAYS_SNORM8, RAYS_UNORM8, RAYS_SNORM10, RAYS_UNORM10 };
/* a vertex format in Metal's numbers (MTLAttributeFormat); false for one that vertices can't have */
static int rays_format(uint32_t format, int *kind, int *components, uint32_t *bytes) {
    static const uint8_t f[][4] = {
        {7, RAYS_UNORM8, 2, 2}, {8, RAYS_UNORM8, 3, 3}, {9, RAYS_UNORM8, 4, 4}, {10, RAYS_SNORM8, 2, 2}, {11, RAYS_SNORM8, 3, 3},
        {12, RAYS_SNORM8, 4, 4}, {19, RAYS_UNORM16, 2, 4}, {20, RAYS_UNORM16, 3, 6}, {21, RAYS_UNORM16, 4, 8}, {22, RAYS_SNORM16, 2, 4},
        {23, RAYS_SNORM16, 3, 6}, {24, RAYS_SNORM16, 4, 8}, {25, RAYS_HALF, 2, 4}, {26, RAYS_HALF, 3, 6}, {27, RAYS_HALF, 4, 8},
        {29, RAYS_FLOAT, 2, 8}, {30, RAYS_FLOAT, 3, 12}, {31, RAYS_FLOAT, 4, 16}, {40, RAYS_SNORM10, 3, 4}, {41, RAYS_UNORM10, 3, 4}};
    for (size_t i = 0; i < sizeof f / sizeof *f; i++)
        if (f[i][0] == format) return *kind = f[i][1], *components = f[i][2], *bytes = f[i][3], 1;
    return 0;
}
static float rays_half(uint16_t h) {
    const uint32_t sign = (uint32_t)(h & 0x8000) << 16, e = h >> 10 & 31, m = h & 0x3ff;
    union { uint32_t u; float f; } v;
    if (!e) return (sign ? -1.0f : 1.0f) * (float)m * 0x1p-24f;
    v.u = sign | (e == 31 ? 0xffu << 23 : (e + 112) << 23) | m << 13;
    return v.f;
}
static void rays_vertex(const uint8_t *p, int kind, int components, float out[3]) {
    out[0] = out[1] = out[2] = 0;
    if (kind == RAYS_SNORM10 || kind == RAYS_UNORM10) {
        uint32_t w;
        memcpy(&w, p, 4);
        for (int i = 0; i < 3; i++) {
            const uint32_t x = w >> (10 * i) & 1023;
            out[i] = kind == RAYS_UNORM10 ? (float)x / 1023.0f : fmaxf((float)((int32_t)(x << 22) >> 22) / 511.0f, -1.0f);
        }
        return;
    }
    for (int i = 0; i < components && i < 3; i++) {
        uint16_t w = 0;
        if (kind == RAYS_FLOAT) memcpy(&out[i], p + 4 * i, 4);
        else if (kind == RAYS_HALF || kind == RAYS_SNORM16 || kind == RAYS_UNORM16) memcpy(&w, p + 2 * i, 2);
        if (kind == RAYS_HALF) out[i] = rays_half(w);
        if (kind == RAYS_UNORM16) out[i] = (float)w / 65535.0f;
        if (kind == RAYS_SNORM16) out[i] = fmaxf((float)(int16_t)w / 32767.0f, -1.0f);
        if (kind == RAYS_UNORM8) out[i] = (float)p[i] / 255.0f;
        if (kind == RAYS_SNORM8) out[i] = fmaxf((float)(int8_t)p[i] / 127.0f, -1.0f);
    }
}

/* the inverse of a 4x3 matrix of columns, as rows; false when it has none */
static int rays_invert(const float *c, float out[3][4]) {
    const double a = c[0], b = c[3], d = c[6], e = c[1], f = c[4], g = c[7], h = c[2], i = c[5], j = c[8];
    const double det = a * (f * j - g * i) - b * (e * j - g * h) + d * (e * i - f * h);
    if (!(fabs(det) > 0) || !isfinite(det)) return 0;
    const double r[3][3] = {{(f * j - g * i) / det, (d * i - b * j) / det, (b * g - d * f) / det},
                            {(g * h - e * j) / det, (a * j - d * h) / det, (d * e - a * g) / det},
                            {(e * i - f * h) / det, (b * h - a * i) / det, (a * f - b * e) / det}};
    for (int k = 0; k < 3; k++) {
        for (int n = 0; n < 3; n++) out[k][n] = (float)(r[k][n] + 0.0); /* no -0 */
        out[k][3] = (float)-(r[k][0] * c[9] + r[k][1] * c[10] + r[k][2] * c[11]);
    }
    return 1;
}
#endif
