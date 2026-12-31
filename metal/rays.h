/*
 * SPDX-License-Identifier: MIT
 * Metal acceleration structures in the format that Nvidia's ray tracing cores (TTU) read, built on the CPU. The same format works
 * on Ampere and Blackwell cards.
 *
 * What the format looks like was found out by SexOS (crates/sex-satin/src/rays.rs, MIT) on an RTX 3070, from the node layout in
 * Mesa's merge request 43624 (ltntpxl, MIT). A binary hierarchy (malum_rays_tree.h) is made first; nodes with up to 12 children
 * come from joining its nodes.
 *
 *   node, 128 bytes: kind and the exponents of its grid (x, y, z), a byte each | where the grid starts, 3 floats | where its leaves
 *     are: bytes from this node, 49 bits, or for boxes their address / 8; and its place among its siblings in the highest 4 bits |
 *     its parent, and its first child, in nodes from this one | 12 children of 8 bytes: least and greatest x, y, z on the grid, a mask,
 *     and what it is. A box goes from start + lo * step to start + (hi + 1) * step, step = 2^(exponent - 135). Children that are nodes
 *     lie one after the other in the list's order, and so do the leaves.
 *   triangle, 128 bytes: three corners | zeros | its number | the sign for whole floats. (Blackwell packs several into one block.)
 *   box: 8 bytes that the cores don't read; the kernel gets their address (struct wf_rays_box).
 *   instance, 64 bytes: 0 | its number + 1 | the root of its tree with a tag in the high bits | world to object, 3 rows of 4
 */
#ifndef WINDFALL_RAYS_H
#define WINDFALL_RAYS_H
#include <stddef.h>
#include <stdint.h>
#include <unistd.h>

#define AIR_RAYS_LEVELS 62 /* of the binary tree */
#define AIR_RAYS_IS_LEAF 0x80000000u
#define AIR_RAYS_NO_CHILD 0xffffffffu
#define AIR_RAYS_COUNT_BITS 3
struct air_rays_node {
    float lo0[3];
    uint32_t child0;
    float hi0[3];
    uint32_t child1;
    float lo1[3];
    uint32_t parent;
    float hi1[3];
    uint32_t pad;
};
#include "../renderer/metal/rwa/malum_rays_tree.h"
#include "rays_nvidia.h"

enum { WF_RAYS_NODE = 128, WF_RAYS_TRIANGLE = 128, WF_RAYS_INSTANCE = 64, WF_RAYS_WIDE = 12 };
enum wf_rays_kind { WF_RAYS_TRIANGLES = 0x60, WF_RAYS_BOXES = 0x00, WF_RAYS_INSTANCES = 0xa0 };

/* Bytes that have no addresses yet: all of them are from their start on (wf_rays_place) */
struct wf_rays_bytes {
    uint8_t *p;
    uint64_t size, room;
};
/* `n` more bytes from a multiple of 128 on, with anything in them; returns where, UINT64_MAX without memory */
static uint64_t wf_rays_space(struct wf_rays_bytes *b, uint64_t n) {
    const uint64_t at = (b->size + 127) & ~127ull, end = at + n;
    if (end > b->room) {
        const uint64_t room = end > 2 * b->room ? end : 2 * b->room;
        uint8_t *p = (uint8_t *)realloc(b->p, room);
        if (!p) return UINT64_MAX;
        b->p = p, b->room = room;
    }
    memset(b->p + b->size, 0, at - b->size);
    b->size = end;
    return at;
}
/* the same, zeroed */
static uint64_t wf_rays_room(struct wf_rays_bytes *b, uint64_t n) {
    const uint64_t at = wf_rays_space(b, n);
    if (at != UINT64_MAX) memset(b->p + at, 0, n);
    return at;
}

/* ---- wide nodes ---- */
/* a child of a joined node: a node of the binary tree, or a leaf */
struct wf_rays_child { struct rays_box b; uint32_t is; };
struct wf_rays_wide { uint32_t node, parent, place, child, leaf; }; /* `node` of the binary tree becomes this one's list, opened;
                                                                      * its first child and first leaf */

static int wf_rays_children(const struct air_rays_node *n, struct wf_rays_child *c) {
    int k = 0;
    for (int i = 0; i < 2; i++) {
        const uint32_t is = i ? n->child1 : n->child0;
        if (is == AIR_RAYS_NO_CHILD) continue;
        memcpy(c[k].b.lo, i ? n->lo1 : n->lo0, 12);
        memcpy(c[k].b.hi, i ? n->hi1 : n->hi0, 12);
        c[k++].is = is;
    }
    return k;
}
/* the exponent of the finest grid with 255 steps over a width */
static int wf_rays_exponent(double wide) {
    if (!(wide > 0)) return 1;
    int e = ilogb(wide / 255) + 135;
    if (e < 1) e = 1;
    while (e < 254 && ldexp(255, e - 135) < wide) e++;
    while (e > 1 && ldexp(255, e - 136) >= wide) e--;
    return e;
}
static uint32_t wf_rays_step(double at, double step, int end) {
    double x = floor(at / step);
    if (end && x >= at / step) x -= 1; /* the greatest names the step it is in, whose end counts */
    return x < 0 ? 0 : x > 255 ? 255 : (uint32_t)x;
}
/* A node's words but for where its leaves, parent and children are */
static void wf_rays_node_words(uint32_t *w, enum wf_rays_kind kind, const struct wf_rays_child *c, int n, const uint8_t *masks) {
    struct rays_box all = rays_nothing;
    for (int i = 0; i < n; i++) rays_grow(&all, &c[i].b);
    w[0] = (uint32_t)kind;
    double step[3], start[3];
    for (int k = 0; k < 3; k++) {
        const float from = n ? all.lo[k] : 0;
        const int e = wf_rays_exponent(n ? (double)all.hi[k] - all.lo[k] : 0);
        w[0] |= (uint32_t)e << (8 + 8 * k);
        memcpy(&w[1 + k], &from, 4);
        step[k] = ldexp(1, e - 135), start[k] = from;
    }
    for (int i = 0; i < n; i++) {
        uint32_t q[6];
        for (int k = 0; k < 3; k++) {
            q[2 * k] = wf_rays_step(c[i].b.lo[k] - start[k], step[k], 0);
            q[2 * k + 1] = wf_rays_step(c[i].b.hi[k] - start[k], step[k], 1);
            if (q[2 * k + 1] < q[2 * k]) q[2 * k + 1] = q[2 * k];
        }
        const uint32_t is = !(c[i].is & AIR_RAYS_IS_LEAF) ? 0 : kind == WF_RAYS_TRIANGLES ? 0x01 : 0x41;
        w[8 + 2 * i] = q[0] | q[1] << 8 | q[2] << 16 | q[3] << 24;
        w[9 + 2 * i] = q[4] | q[5] << 8 | (masks ? masks[i] : 0xffu) << 16 | is << 24;
    }
}

/* threads to use: a power of two, up to 16, for large structures */
static int wf_rays_threads(uint32_t count) {
    int n = 1;
    const long cpus = count < 20000 ? 1 : sysconf(_SC_NPROCESSORS_ONLN);
    while (n * 2 <= cpus && n < RAYS_PARTS) n *= 2;
    return n;
}
/* a node's children: the biggest one is replaced with its own as long as there is room */
static int wf_rays_open(const struct air_rays_node *tree, uint32_t node, struct wf_rays_child *c) {
    int k = wf_rays_children(&tree[node], c);
    float area[WF_RAYS_WIDE];
    for (int i = 0; i < k; i++) area[i] = c[i].is & AIR_RAYS_IS_LEAF ? -1 : rays_area(&c[i].b);
    while (k < WF_RAYS_WIDE) {
        int most = -1;
        float a = -1;
        for (int i = 0; i < k; i++)
            if (area[i] > a) a = area[i], most = i;
        if (most < 0) break;
        struct wf_rays_child two[2];
        const int more = wf_rays_children(&tree[c[most].is], two);
        c[most] = c[--k], area[most] = area[k];
        for (int i = 0; i < more; i++) area[k] = two[i].is & AIR_RAYS_IS_LEAF ? -1 : rays_area(&two[i].b), c[k++] = two[i];
    }
    return k;
}
/* One level of the wide tree after the other, each in parts: a node's children are counted first, which says where they go. */
struct wf_rays_level {
    const struct air_rays_node *tree;
    enum wf_rays_kind kind;
    struct wf_rays_wide *wide;
    uint32_t (*words)[32];
    uint32_t *order;
    uint32_t from; /* the level's first node */
    uint32_t nodes[RAYS_PARTS], leaves[RAYS_PARTS]; /* children of a part's nodes; then where they begin */
};
static void wf_rays_level_count(void *with, int part, uint32_t from, uint32_t to) {
    struct wf_rays_level *l = (struct wf_rays_level *)with;
    uint32_t nodes = 0, leaves = 0;
    for (uint32_t at = l->from + from; at < l->from + to; at++) {
        struct wf_rays_child c[WF_RAYS_WIDE];
        const int k = wf_rays_open(l->tree, l->wide[at].node, c);
        uint32_t *w = l->words[at];
        memset(w, 0, sizeof *l->words);
        wf_rays_node_words(w, l->kind, c, k, NULL);
        l->wide[at].child = nodes, l->wide[at].leaf = leaves;
        for (int i = 0; i < k; i++) c[i].is & AIR_RAYS_IS_LEAF ? leaves++ : nodes++;
    }
    l->nodes[part] = nodes, l->leaves[part] = leaves;
}
static void wf_rays_level_place(void *with, int part, uint32_t from, uint32_t to) {
    struct wf_rays_level *l = (struct wf_rays_level *)with;
    for (uint32_t at = l->from + from; at < l->from + to; at++) {
        struct wf_rays_child c[WF_RAYS_WIDE];
        const int k = wf_rays_open(l->tree, l->wide[at].node, c);
        uint32_t child = l->nodes[part] + l->wide[at].child, leaf = l->leaves[part] + l->wide[at].leaf, *w = l->words[at];
        w[4] = leaf; /* until all nodes are known */
        w[5] = l->wide[at].place << 28;
        w[6] = l->wide[at].parent - at;
        w[7] = child - at; /* never 0, also without children */
        for (int i = 0; i < k; i++) {
            if (c[i].is & AIR_RAYS_IS_LEAF) l->order[leaf++] = c[i].is & ~AIR_RAYS_IS_LEAF;
            else l->wide[child++] = (struct wf_rays_wide){c[i].is, at, (uint32_t)i, 0, 0};
        }
    }
}

/* The tree over the refs, whose leaves' order comes back in `order` (refs' `prim`). `leaf_bytes`: one's size; the leaves follow the
 * nodes, not written yet, from *leaves on. Returns where the root is, UINT64_MAX without memory. */
static uint64_t wf_rays_tree(struct wf_rays_bytes *out, enum wf_rays_kind kind, struct rays_ref *refs, uint32_t n, uint32_t leaf_bytes,
                             uint32_t *order, uint64_t *leaves) {
    /* as rays_hierarchy, with its nodes left where they are: joining them brings them together anyway */
    const int threads = wf_rays_threads(n);
    struct air_rays_node *tree = (struct air_rays_node *)malloc(((size_t)n + 2) * sizeof *tree);
    if (!tree) return UINT64_MAX;
    struct rays_build build = {refs, tree, 1};
    struct rays_task all = {&build, 0, n, 0, 0, 1, threads};
    rays_range(&all);
    uint32_t room = n / 4 + 16, count = 1, placed = 0;
    struct wf_rays_level l = {.tree = tree, .kind = kind, .order = order};
    l.wide = (struct wf_rays_wide *)malloc(room * sizeof *l.wide);
    l.words = (uint32_t(*)[32])malloc((size_t)room * sizeof *l.words);
    int ok = l.wide && l.words;
    if (ok) l.wide[0] = (struct wf_rays_wide){0, 0, 15, 0, 0};
    while (l.from < count && ok) {
        const uint32_t here = count - l.from, end = count;
        const int parts = here < 512 ? 1 : threads;
        rays_parts(here, parts, wf_rays_level_count, &l);
        for (int i = 0; i < parts; i++) {
            const uint32_t nodes = l.nodes[i], some = l.leaves[i];
            l.nodes[i] = count, l.leaves[i] = placed;
            count += nodes, placed += some;
        }
        if (count > room) {
            room = count * 2;
            void *a = realloc(l.wide, room * sizeof *l.wide), *b = realloc(l.words, (size_t)room * sizeof *l.words);
            if (a) l.wide = (struct wf_rays_wide *)a;
            if (b) l.words = (uint32_t(*)[32])b;
            if (!a || !b) ok = 0;
            if (!ok) break;
        }
        rays_parts(here, parts, wf_rays_level_place, &l);
        l.from = end;
    }
    uint64_t root = UINT64_MAX;
    if (ok && (root = wf_rays_space(out, (uint64_t)count * WF_RAYS_NODE)) != UINT64_MAX) {
        const uint64_t first = *leaves = wf_rays_space(out, (uint64_t)placed * leaf_bytes);
        if (first == UINT64_MAX) root = UINT64_MAX;
        for (uint32_t i = 0; i < count && root != UINT64_MAX; i++) {
            uint32_t *w = l.words[i];
            const uint64_t from = first + (uint64_t)w[4] * leaf_bytes - (root + (uint64_t)i * WF_RAYS_NODE);
            w[4] = (uint32_t)from;
            w[5] |= (uint32_t)(from >> 32) & 0x1ffff;
            if (w[7] + i >= count) w[7] = i + 1 < count ? count - 1 - i : 1; /* it has no children: any node will do */
        }
        if (root != UINT64_MAX) memcpy(out->p + root, l.words, (size_t)count * sizeof *l.words);
    }
    free(tree);
    free(l.wide);
    free(l.words);
    return root;
}

/* For RDNA4 instead: set it once, before the first structure */
static int wf_rays_amd;
struct wf_rays_shape { /* a primitive structure on the card */
    uint64_t roots[2]; /* addresses; 0: none */
    uint64_t geometries;
    uint32_t count, table_offset, flags;
    int opaque;
    struct rays_box box;
};
struct wf_rays_instance_in {
    float to_world[12]; /* 4 columns of 3 */
    uint32_t mask, options, user_id, table_offset;
    const struct wf_rays_shape *shape; /* NULL: nothing to hit */
};
#include "rays_amd.h"
/* ---- a primitive structure ---- */
struct wf_rays_geometry_in { /* its memory has been checked to hold all of it */
    int boxes, opaque;
    uint32_t count;          /* triangles or boxes */
    const uint8_t *vertices; /* or the boxes: two packed corners each */
    uint64_t vertex_count;   /* that fit: a triangle with an index past them is left out */
    uint32_t stride, format;
    const uint8_t *indices;  /* NULL: the vertices in order */
    int wide;                /* 32-bit indices */
    const float *transform;  /* 4 columns of 3, or NULL */
    uint32_t table_offset;
    const uint8_t *data;     /* of each primitive, or NULL */
    uint32_t data_stride, data_size;
};
struct wf_rays_primitive {
    struct wf_rays_bytes bytes;
    uint64_t roots[2];  /* of the triangles' tree and the boxes', in the bytes; UINT64_MAX: none */
    uint64_t geometries; /* struct wf_rays_geometry, in the bytes */
    uint32_t count, table_offset, flags; /* of the geometries, and the first one's */
    uint32_t boxes_nodes; /* of the boxes' tree */
    int opaque;          /* nothing but opaque triangles */
    struct rays_box box;
};
/* The triangles as the cores want them, in the leaves' order */
struct wf_rays_leaves {
    float (*corners)[9];
    const uint32_t *order, *numbers;
    uint8_t *to;
};
static void wf_rays_leaves(void *with, int part, uint32_t from, uint32_t to) {
    const struct wf_rays_leaves *l = (const struct wf_rays_leaves *)with;
    (void)part;
    for (uint32_t i = from; i < to; i++) {
        const uint32_t p = l->order[i];
        uint32_t w[32] = {0};
        for (int k = 0; k < 9; k++) l->corners[p][k] += 0.0f; /* no -0 */
        memcpy(w, l->corners[p], 36);
        w[30] = 1u << 31 | l->numbers[p];
        w[31] = 0x20007fff;
        memcpy(l->to + (size_t)i * sizeof w, w, sizeof w);
    }
}
/* NULL, or what is wrong */
static const char *wf_rays_primitive_make(struct wf_rays_primitive *out, const struct wf_rays_geometry_in *g, uint32_t count) {
    memset(out, 0, sizeof *out);
    out->roots[0] = out->roots[1] = UINT64_MAX;
    out->count = count, out->opaque = 1, out->box = rays_nothing;
    uint64_t total[2] = {0, 0};
    for (uint32_t i = 0; i < count; i++) total[g[i].boxes != 0] += g[i].count;
    if (total[0] + total[1] >= 1u << 28) return "too many primitives";
    if ((out->geometries = wf_rays_room(&out->bytes, (uint64_t)(count + 1) * sizeof(struct wf_rays_geometry))) == UINT64_MAX) return "out of memory";
    if (count) out->table_offset = g[0].table_offset, out->flags = g[0].opaque ? WF_RAYS_GEOMETRY_OPAQUE : 0;
    uint32_t before = 0; /* primitives */
    for (uint32_t i = 0; i < count; before += g[i++].count) {
        struct wf_rays_geometry of = {.first = before, .table_offset = g[i].table_offset, .flags = g[i].opaque ? WF_RAYS_GEOMETRY_OPAQUE : 0};
        if (g[i].count && (!g[i].opaque || g[i].boxes)) out->opaque = 0;
        of.data = out->geometries + count * sizeof of; /* none: zeros for a kernel that reads it anyway, as app_rays.metal does */
        if (g[i].data && g[i].count) {
            of.data_stride = (g[i].data_size + 15) & ~15u;
            of.data = wf_rays_room(&out->bytes, (uint64_t)of.data_stride * g[i].count);
            if (of.data == UINT64_MAX) return free(out->bytes.p), out->bytes.p = NULL, "out of memory";
            for (uint32_t k = 0; k < g[i].count; k++)
                memcpy(out->bytes.p + of.data + (size_t)of.data_stride * k, g[i].data + (size_t)g[i].data_stride * k, g[i].data_size);
        }
        memcpy(out->bytes.p + out->geometries + i * sizeof of, &of, sizeof of);
    }
    for (int boxes = 0; boxes < 2; boxes++) {
        if (!total[boxes]) continue;
        const char *wrong = NULL;
        struct rays_ref *refs = (struct rays_ref *)malloc(total[boxes] * sizeof *refs);
        float (*corners)[9] = boxes ? NULL : (float(*)[9])malloc(total[0] * sizeof *corners);
        uint32_t *order = (uint32_t *)malloc(total[boxes] * sizeof *order), *numbers = (uint32_t *)malloc(total[boxes] * sizeof *numbers);
        uint32_t n = 0, first = 0;
        if (!refs || !order || !numbers || (!boxes && !corners)) wrong = "out of memory";
        for (uint32_t i = 0; i < count && !wrong; first += g[i++].count) {
            if ((g[i].boxes != 0) != boxes || !g[i].count) continue;
            int kind = RAYS_FLOAT, components = 3;
            uint32_t bytes;
            if (!boxes && !rays_format(g[i].format, &kind, &components, &bytes)) {
                wrong = "vertices in a format they can't have";
                break;
            }
            const int plain = !boxes && kind == RAYS_FLOAT && components == 3 && !g[i].transform;
            const float *m = g[i].transform;
            for (uint32_t k = 0; k < g[i].count; k++) {
                struct rays_box b = rays_nothing;
                int gone = 0;
                if (boxes) {
                    float c[6];
                    memcpy(c, g[i].vertices + (size_t)g[i].stride * k, sizeof c);
                    memcpy(b.lo, c, 12), memcpy(b.hi, c + 3, 12);
                    for (int a = 0; a < 3; a++) gone |= !(b.lo[a] <= b.hi[a]) || !isfinite(b.lo[a]) || !isfinite(b.hi[a]);
                }
                for (int c = 0; c < 3 && !boxes && !gone; c++) {
                    uint32_t at = 3 * k + (uint32_t)c;
                    uint16_t narrow;
                    if (g[i].indices && g[i].wide) memcpy(&at, g[i].indices + 4 * (size_t)at, 4);
                    else if (g[i].indices) memcpy(&narrow, g[i].indices + 2 * (size_t)at, 2), at = narrow;
                    if (at >= g[i].vertex_count) {
                        gone = 1;
                        break;
                    }
                    float v[3], *to = corners[n] + 3 * c;
                    const uint8_t *from = g[i].vertices + (size_t)g[i].stride * at;
                    if (plain) memcpy(v, from, 12);
                    else rays_vertex(from, kind, components, v);
                    for (int a = 0; a < 3; a++) to[a] = m ? m[a] * v[0] + m[3 + a] * v[1] + m[6 + a] * v[2] + m[9 + a] : v[a];
                    /* a triangle with a corner that is no number is not there (Metal's way to leave one out) */
                    gone |= !isfinite(to[0]) || !isfinite(to[1]) || !isfinite(to[2]);
                    rays_grow_point(&b, to);
                }
                if (gone) continue;
                rays_grow(&out->box, &b);
                refs[n] = (struct rays_ref){b, n};
                numbers[n++] = first + k;
            }
        }
        uint64_t leaves = 0;
        if (!wrong && n && wf_rays_amd) {
            const struct wf_amd_leaves from = {.corners = corners, .numbers = numbers};
            if ((out->roots[boxes] = wf_amd_tree(&out->bytes, refs, n, &from)) == UINT64_MAX) wrong = "out of memory";
            n = 0; /* its leaves are there */
        }
        if (!wrong && n) {
            out->roots[boxes] = wf_rays_tree(&out->bytes, boxes ? WF_RAYS_BOXES : WF_RAYS_TRIANGLES, refs, n,
                                             boxes ? sizeof(struct wf_rays_box) : WF_RAYS_TRIANGLE, order, &leaves);
            if (out->roots[boxes] == UINT64_MAX) wrong = "out of memory";
            else if (boxes) out->boxes_nodes = (uint32_t)((leaves - out->roots[1]) / WF_RAYS_NODE);
        }
        for (uint32_t i = 0; i < n && !wrong && boxes; i++) {
            const struct wf_rays_box b = {numbers[order[i]], 0};
            memcpy(out->bytes.p + leaves + i * sizeof b, &b, sizeof b);
        }
        if (n && !wrong && !boxes) {
            struct wf_rays_leaves l = {corners, order, numbers, out->bytes.p + leaves};
            rays_parts(n, wf_rays_threads(n), wf_rays_leaves, &l);
        }
        free(refs);
        free(corners);
        free(order);
        free(numbers);
        if (wrong) {
            free(out->bytes.p);
            out->bytes.p = NULL;
            return wrong;
        }
    }
    return NULL;
}
/* Once it's known where the bytes will be: the primitives' data and lists of boxes are found by their address */
static void wf_rays_primitive_place(struct wf_rays_primitive *p, uint64_t address) {
    for (uint32_t i = 0; i < p->count; i++) {
        struct wf_rays_geometry *g = (struct wf_rays_geometry *)(void *)(p->bytes.p + p->geometries) + i;
        g->data += address;
    }
    if (p->roots[1] == UINT64_MAX) return;
    for (uint32_t i = 0; i < p->boxes_nodes; i++) {
        const uint64_t at = p->roots[1] + (uint64_t)i * WF_RAYS_NODE;
        uint32_t w[2];
        memcpy(w, p->bytes.p + at + 16, 8);
        const uint64_t list = address + at + ((uint64_t)(w[1] & 0x1ffff) << 32 | w[0]);
        w[0] = (uint32_t)(list >> 3);
        w[1] = (w[1] & 0xf0000000u) | ((uint32_t)(list >> 35) & 0x1ffff);
        memcpy(p->bytes.p + at + 16, w, 8);
    }
}

/* ---- the structure that a ray starts in ---- */
/* A primitive structure is one instance that stays where it is */
static struct wf_rays_instance_in wf_rays_alone(const struct wf_rays_shape *s) {
    return (struct wf_rays_instance_in){{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}, 0xffffffffu, 0, 0, 0, s};
}
struct wf_rays_scene {
    struct wf_rays_bytes bytes; /* the records are at 0 */
    struct wf_rays_head head;   /* its root is where that is in the bytes until wf_rays_scene_place */
};
/* a mask among the 8 of the head, and which bit it is */
static uint32_t wf_rays_mask(struct wf_rays_head *h, uint32_t mask) {
    for (uint32_t i = 0; i < WF_RAYS_MASKS; i++) {
        if (!h->masks[i]) h->masks[i] = mask;
        if (h->masks[i] == mask) return 1u << i;
    }
    h->masks[WF_RAYS_MASKS - 1] |= mask;
    h->flags |= WF_RAYS_MIXED_MASKS;
    return 1u << (WF_RAYS_MASKS - 1);
}
static const char *wf_rays_scene_make(struct wf_rays_scene *out, const struct wf_rays_instance_in *in, uint32_t count) {
    memset(out, 0, sizeof *out);
    if (count >= 1u << 28) return "too many instances";
    struct rays_ref *refs = (struct rays_ref *)malloc(((size_t)count * 2 + 1) * sizeof *refs);
    uint32_t *order = (uint32_t *)malloc(((size_t)count * 2 + 1) * sizeof *order);
    uint8_t *bits = (uint8_t *)calloc((size_t)count + 1, 1);
    const char *wrong = refs && order && bits && wf_rays_room(&out->bytes, ((uint64_t)count + 1) * sizeof(struct wf_rays_record)) != UINT64_MAX
                            ? NULL : "out of memory";
    uint32_t n = 0;
    out->head.count = count;
    out->head.flags = WF_RAYS_ALL_OPAQUE;
    for (uint32_t i = 0; i < count && !wrong; i++) {
        const struct wf_rays_shape *s = in[i].shape;
        const float *c = in[i].to_world;
        struct wf_rays_record r = {.user_id = in[i].user_id, .table_offset = in[i].table_offset, .mask = in[i].mask, .flags = in[i].options & 15};
        float back[3][4];
        const int whole = rays_invert(c, back);
        if (whole) memcpy(r.to_object, back, sizeof r.to_object);
        for (int k = 0; k < 3; k++)
            for (int m = 0; m < 4; m++) r.to_world[4 * k + m] = c[3 * m + k];
        if (s) {
            r.geometries = s->geometries, r.geometry_count = s->count, r.geometry_flags = s->flags;
            if (s->count == 1) r.table_offset += s->table_offset;
        }
        memcpy(out->bytes.p + i * sizeof r, &r, sizeof r);
        if (!s || !whole || !in[i].mask || (!s->roots[0] && !s->roots[1])) continue;
        struct rays_box w;
        int finite = 1;
        for (int k = 0; k < 3; k++) {
            /* a little larger than it is: the ray is moved into the object's space, and rounded there */
            double lo = c[9 + k], hi = lo, big = fabs(lo);
            for (int m = 0; m < 3; m++) {
                const double x = (double)c[3 * m + k] * s->box.lo[m], y = (double)c[3 * m + k] * s->box.hi[m];
                lo += fmin(x, y), hi += fmax(x, y), big += fmax(fabs(x), fabs(y));
            }
            w.lo[k] = (float)(lo - big * 1e-6), w.hi[k] = (float)(hi + big * 1e-6);
            finite &= isfinite(w.lo[k]) && isfinite(w.hi[k]);
        }
        if (!finite) continue;
        bits[i] = (uint8_t)wf_rays_mask(&out->head, in[i].mask);
        const int opaque = r.flags & WF_RAYS_OPAQUE ? !s->roots[1] : s->opaque && !(r.flags & WF_RAYS_NON_OPAQUE);
        if (!opaque) out->head.flags &= ~WF_RAYS_ALL_OPAQUE;
        if (s->roots[1]) out->head.flags |= WF_RAYS_HAS_BOXES;
        for (uint32_t k = 0; k < 2; k++)
            if (s->roots[k]) refs[n++] = (struct rays_ref){w, 2 * i + k};
    }
    uint64_t leaves = 0;
    if (wf_rays_amd) {
        const struct wf_amd_leaves from = {.in = in, .bits = bits};
        if (!wrong && count >= 1u << 24) wrong = "too many instances";
        if (!wrong && (out->head.root = wf_amd_tree(&out->bytes, refs, n, &from)) == UINT64_MAX) wrong = "out of memory";
    } else if (!wrong && (out->head.root = wf_rays_tree(&out->bytes, WF_RAYS_INSTANCES, refs, n, WF_RAYS_INSTANCE, order, &leaves)) == UINT64_MAX)
        wrong = "out of memory";
    for (uint32_t i = 0; i < n && !wrong && !wf_rays_amd; i++) {
        const uint32_t which = order[i] / 2;
        const uint64_t root = in[which].shape->roots[order[i] & 1];
        struct wf_rays_record r;
        memcpy(&r, out->bytes.p + which * sizeof r, sizeof r);
        /* 0x14: the cores don't cull by the side; the kernel does, by Metal's rules */
        uint32_t w[16] = {0, which + 1, (uint32_t)root, (uint32_t)(root >> 32) | 0x14000000u};
        memcpy(w + 4, r.to_object, sizeof r.to_object);
        memcpy(out->bytes.p + leaves + (size_t)i * sizeof w, w, sizeof w);
    }
    /* the leaves' masks, then the nodes' from the last one up: children come after their parents */
    if (!wrong && !wf_rays_amd) {
        const uint32_t nodes = (uint32_t)((leaves - out->head.root) / WF_RAYS_NODE);
        uint8_t *below = (uint8_t *)calloc(nodes + 1, 1);
        uint32_t (*w)[32] = (uint32_t(*)[32])(void *)(out->bytes.p + out->head.root);
        if (!below) wrong = "out of memory";
        for (uint32_t i = nodes; i-- && below;) {
            uint32_t leaf = (uint32_t)((out->head.root + (uint64_t)i * WF_RAYS_NODE + w[i][4] - leaves) / WF_RAYS_INSTANCE), child = i + w[i][7];
            for (int k = 0; k < WF_RAYS_WIDE; k++) {
                uint32_t *c = &w[i][8 + 2 * k];
                if (!(c[0] | c[1])) break;
                const uint8_t mask = c[1] >> 24 ? bits[order[leaf++] / 2] : below[child++];
                c[1] = (c[1] & ~0xff0000u) | (uint32_t)mask << 16;
                below[i] |= mask;
            }
        }
        free(below);
    }
    free(refs);
    free(order);
    free(bits);
    if (wrong) {
        free(out->bytes.p);
        out->bytes.p = NULL;
    }
    return wrong;
}
static void wf_rays_scene_place(struct wf_rays_scene *s, uint64_t address) {
    s->head.records = address;
    s->head.root += address;
    if (!wf_rays_amd) s->head.root |= 0x10000000ull << 32; /* the cores want the tag with it */
}
/* Bytes that an app is told a structure needs; it's not our memory, which is made when it's built */
static uint64_t wf_rays_most(uint64_t primitives, uint64_t instances) {
    return 65536 + 176 * primitives + 448 * instances;
}
#endif
