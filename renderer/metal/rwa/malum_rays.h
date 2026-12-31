/*
 * SPDX-License-Identifier: MIT
 * Building the acceleration structures that apps' shaders trace rays through (air_rays.h has their layout), on the CPU.
 */
#ifndef MALUM_RAYS_H
#define MALUM_RAYS_H
#include "air_rays.h"
#include "malum_rays_tree.h"

/* ---- what is built ---- */
/* one geometry; the memory has been checked to hold all of it */
struct rays_geometry {
    int boxes, opaque;
    uint32_t count;          /* triangles or boxes */
    const uint8_t *vertices; /* or the boxes: two packed corners each */
    uint64_t vertex_count;   /* that fit: a triangle with an index past them is left out */
    uint32_t stride, format;
    const uint8_t *indices;  /* NULL: the vertices in order */
    int wide;                /* 32-bit indices */
    const uint8_t *transform; /* a packed 4x3 matrix of columns, or NULL */
    const uint8_t *data;     /* per primitive, or NULL */
    uint32_t data_stride, data_size;
    uint32_t table_offset;   /* of its intersection functions */
};
struct rays_instance {
    const float *columns; /* a packed 4x3 matrix */
    uint32_t mask, options, user_id, table_offset;
    uint32_t blas;        /* in the list of primitive structures; ~0 for none */
};

/* The build makes its result with this: `bytes` of zeroed memory, or NULL */
typedef uint8_t *(*rays_memory)(void *arg, size_t bytes);

static size_t rays_align(size_t n) { return (n + 63) & ~(size_t)63; }

/* NULL, or what is wrong */
static const char *rays_build_primitive(const struct rays_geometry *g, uint32_t geometries, rays_memory memory, void *arg) {
    uint64_t total = 0, extra = 0;
    int tables = 0;
    for (uint32_t i = 0; i < geometries; i++) {
        total += g[i].count;
        if (g[i].data) extra += (uint64_t)g[i].count * ((g[i].data_size + 15u) & ~15u);
        tables |= g[i].table_offset != 0;
    }
    if (total >= 1u << (31 - AIR_RAYS_COUNT_BITS)) return "too many primitives";
    struct rays_ref *refs = malloc((total + 1) * sizeof *refs);
    struct air_rays_prim *prims = malloc((total + 1) * sizeof *prims);
    struct air_rays_node *nodes = NULL;
    const char *wrong = !refs || !prims ? "out of memory" : NULL;
    uint32_t n = 0, n_nodes = 0;
    for (uint32_t i = 0; i < geometries && !wrong; i++) {
        int kind = RAYS_FLOAT, components = 3;
        uint32_t bytes;
        if (!g[i].count) continue;
        if (!g[i].boxes && !rays_format(g[i].format, &kind, &components, &bytes)) wrong = "vertices in a format they can't have";
        float m[12];
        if (g[i].transform) memcpy(m, g[i].transform, sizeof m);
        for (uint32_t k = 0; k < g[i].count && !wrong; k++) {
            struct air_rays_prim *p = &prims[n];
            *p = (struct air_rays_prim){.id = k, .geometry = i | (g[i].opaque ? 0 : AIR_RAYS_NON_OPAQUE) | (g[i].boxes ? AIR_RAYS_BOX : 0)};
            struct rays_box b = rays_nothing;
            if (g[i].boxes) {
                float c[6];
                memcpy(c, g[i].vertices + (size_t)g[i].stride * k, sizeof c);
                memcpy(p->v0, c, 12), memcpy(p->v1, c + 3, 12);
                memcpy(b.lo, c, 12), memcpy(b.hi, c + 3, 12);
                if (!(b.lo[0] <= b.hi[0] && b.lo[1] <= b.hi[1] && b.lo[2] <= b.hi[2])) continue;
            } else {
                int gone = 0;
                for (int c = 0; c < 3; c++) {
                    uint32_t at = 3 * k + (uint32_t)c;
                    uint16_t narrow;
                    if (g[i].indices && g[i].wide) memcpy(&at, g[i].indices + 4 * (size_t)at, 4);
                    else if (g[i].indices) memcpy(&narrow, g[i].indices + 2 * (size_t)at, 2), at = narrow;
                    float v[3], *to = c == 0 ? p->v0 : c == 1 ? p->v1 : p->v2;
                    if (at >= g[i].vertex_count) {
                        gone = 1;
                        break;
                    }
                    rays_vertex(g[i].vertices + (size_t)g[i].stride * at, kind, components, v);
                    for (int a = 0; a < 3; a++) to[a] = g[i].transform ? m[a] * v[0] + m[3 + a] * v[1] + m[6 + a] * v[2] + m[9 + a] : v[a];
                    /* a triangle with a corner that is no number is not there (Metal's way to leave one out) */
                    gone |= !isfinite(to[0]) || !isfinite(to[1]) || !isfinite(to[2]);
                    rays_grow_point(&b, to);
                }
                if (gone) continue;
            }
            refs[n] = (struct rays_ref){b, n};
            n++;
        }
    }
    if (!wrong && !(n_nodes = rays_hierarchy(refs, n, AIR_RAYS_LEAF, &nodes))) wrong = "out of memory";
    if (!wrong) {
        const size_t at_nodes = sizeof(struct air_rays_header), at_prims = rays_align(at_nodes + n_nodes * sizeof *nodes),
                     at_data = rays_align(at_prims + n * sizeof *prims), at_tables = at_data + extra,
                     size = at_tables + (tables ? 16 * (size_t)geometries : 0);
        uint8_t *out = size > UINT32_MAX - 64 ? NULL : memory(arg, rays_align(size));
        if (!out) wrong = size > UINT32_MAX - 64 ? "an acceleration structure over 4 GB" : "out of memory";
        else {
            struct air_rays_header h = {.magic = AIR_RAYS_PRIMITIVE, .nodes = (uint32_t)at_nodes, .prims = (uint32_t)at_prims, .count = n,
                                        .size_lo = (uint32_t)rays_align(size), .tables = tables ? (uint32_t)at_tables : 0};
            const struct rays_box all = rays_bounds(refs, n);
            memcpy(h.lo, all.lo, 12), memcpy(h.hi, all.hi, 12);
            memcpy(out, &h, sizeof h);
            memcpy(out + at_nodes, nodes, n_nodes * sizeof *nodes);
            for (uint32_t i = 0; tables && i < geometries; i++) memcpy(out + at_tables + 16 * (size_t)i, (uint32_t[4]){g[i].table_offset}, 16);
            size_t data = at_data;
            for (uint32_t i = 0; i < n; i++) {
                struct air_rays_prim p = prims[refs[i].prim];
                const struct rays_geometry *of = &g[p.geometry & AIR_RAYS_GEOMETRY];
                if (of->data) {
                    memcpy(out + data, of->data + (size_t)of->data_stride * p.id, of->data_size);
                    p.data = (uint32_t)data;
                    data += (of->data_size + 15u) & ~15u;
                }
                memcpy(out + at_prims + i * sizeof p, &p, sizeof p);
            }
        }
    }
    free(refs);
    free(prims);
    free(nodes);
    return wrong;
}

/* A primitive structure for the instances: its bytes, and its size. One that is empty or missing can't be hit */
struct rays_blas { const uint8_t *p; size_t size; uint32_t at; int fresh; };
/* `same` says whether the memory may still hold blas[i] at blas[i].at from the last build; it is then not copied again */
static const char *rays_build_instance(const struct rays_instance *in, uint32_t count, struct rays_blas *blas, uint32_t n_blas,
                                       rays_memory memory, void *arg, int (*same)(void *arg, uint32_t i, uint32_t at)) {
    if (count >= 1u << 24) return "too many instances";
    struct rays_ref *refs = malloc((count + 1) * sizeof *refs);
    struct air_rays_instance *all = calloc(count + 1, sizeof *all);
    struct air_rays_node *nodes = NULL;
    const char *wrong = !refs || !all ? "out of memory" : NULL;
    uint32_t n = 0, n_nodes = 0;
    /* the nodes' room is the most they can need, so that nothing after them moves when only the instances do */
    const size_t at_nodes = sizeof(struct air_rays_header), at_all = at_nodes + (count > 1 ? count : 1) * sizeof *nodes;
    size_t size = rays_align(at_all + count * sizeof *all);
    for (uint32_t i = 0; i < n_blas; i++) {
        if (!blas[i].p) continue;
        blas[i].at = (uint32_t)size;
        size += rays_align(blas[i].size);
        if (size > UINT32_MAX - 64) wrong = "an acceleration structure over 4 GB";
    }
    for (uint32_t i = 0; i < count && !wrong; i++) {
        const float *c = in[i].columns;
        struct air_rays_instance *o = &all[i];
        o->mask = in[i].mask, o->options = in[i].options, o->user_id = in[i].user_id, o->table_offset = in[i].table_offset;
        for (int k = 0; k < 3; k++)
            for (int m = 0; m < 4; m++) o->to_world[k][m] = c[3 * m + k];
        const struct rays_blas *b = in[i].blas < n_blas && blas[in[i].blas].p ? &blas[in[i].blas] : NULL;
        if (!rays_invert(c, o->to_object) || !b) continue;
        o->blas = b->at;
        struct air_rays_header h;
        memcpy(&h, b->p, sizeof h);
        if (h.magic != AIR_RAYS_PRIMITIVE || h.lo[0] > h.hi[0]) continue;
        struct rays_box w;
        int finite = 1;
        for (int k = 0; k < 3; k++) {
            /* a little larger than it is: the ray is moved into the object's space, and rounded there */
            double lo = c[9 + k], hi = lo, big = fabs(lo);
            for (int m = 0; m < 3; m++) {
                const double x = (double)c[3 * m + k] * h.lo[m], y = (double)c[3 * m + k] * h.hi[m];
                lo += fmin(x, y), hi += fmax(x, y), big += fmax(fabs(x), fabs(y));
            }
            w.lo[k] = (float)(lo - big * 1e-6), w.hi[k] = (float)(hi + big * 1e-6);
            finite &= isfinite(w.lo[k]) && isfinite(w.hi[k]);
        }
        if (finite) refs[n++] = (struct rays_ref){w, i};
    }
    if (!wrong && !(n_nodes = rays_hierarchy(refs, n, 1, &nodes))) wrong = "out of memory";
    if (!wrong) {
        uint8_t *out = memory(arg, size);
        if (!out) wrong = "out of memory";
        else {
            struct air_rays_header h = {.magic = AIR_RAYS_INSTANCE, .nodes = (uint32_t)at_nodes, .instances = (uint32_t)at_all, .count = count,
                                        .size_lo = (uint32_t)size};
            const struct rays_box bounds = rays_bounds(refs, n);
            memcpy(h.lo, bounds.lo, 12), memcpy(h.hi, bounds.hi, 12);
            memcpy(out, &h, sizeof h);
            memcpy(out + at_nodes, nodes, n_nodes * sizeof *nodes);
            memcpy(out + at_all, all, count * sizeof *all);
            for (uint32_t i = 0; i < n_blas; i++)
                if (blas[i].p && !(same && same(arg, i, blas[i].at))) memcpy(out + blas[i].at, blas[i].p, blas[i].size);
        }
    }
    free(refs);
    free(all);
    free(nodes);
    return wrong;
}
#endif
