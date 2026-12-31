/*
 * SPDX-License-Identifier: MIT
 * Ray tracing for Nvidia cards and RDNA4 on the CPU: random scenes built by rays.h, and Metal's kernels as the compiler changes them
 * (air_rays_nv.cpp), with a model of the ray tracing cores that they ask. The answers are compared with a search in double precision that
 * looks at every triangle and box (renderer/test/app_rays.h). Built and run by test_rays.sh.
 *   test_rays SEED ROUNDS            Nvidia
 *   test_rays SEED ROUNDS ENTRIES    RDNA4, with stacks of so many entries: 16 on the card, fewer to test what happens when they are full
 *
 * The model of the cores follows that of SexOS (crates/sex-satin/tests/cores, MIT), made from what an RTX 3070 answers.
 */
#include <assert.h>
#include <emmintrin.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define RAY_SHAPES_HOST
#define dot shape_dot /* others have these names too */
#define cross shape_cross
#define at shape_at
#include "../compiler/ray_shapes.c"
#undef dot
#undef cross
#undef at
#include "rays.h"
#include "malum_app_proto.h"

/* ---- the cores ---- */
struct met { double t; uint32_t hit[4], instance; int box; };
struct shot { double o[3], d[3], tmin; uint32_t mask; };
static struct met *met;
static uint32_t n_met, room_met;
static uint64_t sessions, seen_nodes, seen_triangles;
static struct met *meet(void) {
    if (n_met == room_met) met = realloc(met, (room_met = room_met * 2 + 64) * sizeof *met);
    return memset(&met[n_met++], 0, sizeof *met);
}
static double dfloat(uint32_t w) {
    float x;
    memcpy(&x, &w, 4);
    return x;
}
static uint32_t bits_of(double x) {
    const float a = (float)x + 0.0f;
    uint32_t w;
    memcpy(&w, &a, 4);
    return w;
}
static void ttu_cross(const double *a, const double *b, double *o) {
    o[0] = a[1] * b[2] - a[2] * b[1], o[1] = a[2] * b[0] - a[0] * b[2], o[2] = a[0] * b[1] - a[1] * b[0];
}
static double ttu_dot(const double *a, const double *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static void ttu_triangle(const uint32_t *w, const struct shot *s, uint32_t instance) {
    seen_triangles++;
    assert(w[31] == 0x20007fff && w[30] >> 31);
    for (int k = 9; k < 30; k++) assert(!w[k]);
    double v[3][3], x[3];
    for (int k = 0; k < 9; k++) v[k / 3][k % 3] = dfloat(w[k]) - s->o[k % 3];
    ttu_cross(v[2], v[0], x);
    const double b1 = ttu_dot(s->d, x);
    ttu_cross(v[0], v[1], x);
    const double b2 = ttu_dot(s->d, x);
    ttu_cross(v[1], v[2], x);
    const double b0 = ttu_dot(s->d, x), sum = b0 + b1 + b2;
    if (sum == 0 || !(fmin(fmin(b0, b1), b2) >= 0 || fmax(fmax(b0, b1), b2) <= 0)) return;
    struct met *m = meet();
    m->t = (b0 * ttu_dot(v[0], s->d) + b1 * ttu_dot(v[1], s->d) + b2 * ttu_dot(v[2], s->d)) / sum / ttu_dot(s->d, s->d);
    m->hit[0] = w[30], m->hit[1] = bits_of(m->t);
    m->hit[2] = bits_of(fabs(b1 / sum)) | (uint32_t)(sum > 0) << 31, m->hit[3] = bits_of(fabs(b2 / sum));
    m->instance = instance;
}
static void ttu_node(uint64_t at, const struct shot *s, uint32_t instance, int depth) {
    seen_nodes++;
    assert(!(at & 127) && depth < 40);
    const uint32_t *w = (const void *)(uintptr_t)at;
    assert(w[7]);
    const uint32_t kind = w[0] & 0xff;
    uint64_t leaf = 0, child = at + (uint64_t)w[7] * 128;
    const uint64_t offset = (uint64_t)w[5] << 32 | w[4], relative = at + (uint64_t)((int64_t)(offset << 15) >> 15),
                   absolute = ((uint64_t)(w[5] & 0x1ffff) << 32 | w[4]) << 3;
    for (uint32_t i = 0; i < 12; i++) {
        const uint32_t *c = &w[8 + 2 * i], is = c[1] >> 24;
        if (!c[0] && !c[1]) continue;
        const uint32_t q[6] = {c[0] & 255, c[0] >> 8 & 255, c[0] >> 16 & 255, c[0] >> 24, c[1] & 255, c[1] >> 8 & 255};
        double t0 = s->tmin, t1 = INFINITY; /* all along the ray, so that a shorter one counts the same answers */
        int out = 0;
        for (int k = 0; k < 3; k++) {
            const double step = ldexp(1, (int)(w[0] >> (8 + 8 * k) & 255) - 135), start = dfloat(w[1 + k]);
            const double lo = start + q[2 * k] * step - s->o[k], hi = start + (q[2 * k + 1] + 1) * step - s->o[k];
            if (s->d[k] == 0) out |= lo > 0 || hi < 0;
            else t0 = fmax(t0, fmin(lo / s->d[k], hi / s->d[k])), t1 = fmin(t1, fmax(lo / s->d[k], hi / s->d[k]));
        }
        const int hit = !out && t0 <= t1 + 1e-6 * fabs(t1) && (instance || c[1] >> 16 & 255 & s->mask);
        if (!is) {
            if (hit) {
                const uint32_t *below = (const void *)(uintptr_t)child;
                assert(child + (uint64_t)((int64_t)(int32_t)below[6] * 128) == at && below[5] >> 28 == i);
                ttu_node(child, s, instance, depth + 1);
            }
            child += 128;
            continue;
        }
        const uint64_t me = leaf++;
        assert(kind == 0x60 ? is == 1 : (kind == 0 || kind == 0xa0) && is == 0x41);
        if (!hit) continue;
        if (kind == 0x60) {
            assert(instance);
            ttu_triangle((const void *)(uintptr_t)(relative + me * 128), s, instance);
        } else if (kind == 0) {
            assert(instance);
            struct met *m = meet();
            const uint64_t a = absolute / 8 + me;
            m->hit[0] = (uint32_t)a, m->hit[1] = (uint32_t)(a >> 32), m->hit[3] = 0xa0000001;
            m->instance = instance, m->box = 1;
        } else {
            assert(!instance);
            const uint32_t *l = (const void *)(uintptr_t)(relative + me * 64);
            struct shot in = *s;
            for (int r = 0; r < 3; r++) {
                in.o[r] = dfloat(l[7 + 4 * r]), in.d[r] = 0;
                for (int k = 0; k < 3; k++) in.o[r] += dfloat(l[4 + 4 * r + k]) * s->o[k], in.d[r] += dfloat(l[4 + 4 * r + k]) * s->d[k];
            }
            assert(l[3] >> 24 == 0x14 && l[1]);
            ttu_node((uint64_t)(l[3] & 0xffffff) << 32 | l[2], &in, l[1], depth + 1);
        }
    }
}
struct answer { __m128i to[3], place, hit; };
/* air2nir.ray_session */
void session(struct answer *a, __m128i q00, __m128i q04, __m128i q05, __m128i q08, __m128i at0, __m128i at1, __m128i at2, int first) __asm__("air2nir.ray_session");
void session(struct answer *a, __m128i q00, __m128i q04, __m128i q05, __m128i q08, __m128i at0, __m128i at1, __m128i at2, int first) {
    uint32_t c[4], how[4], o[4], d[4], at[4], root[4];
    _mm_storeu_si128((void *)c, q00), _mm_storeu_si128((void *)how, q08), _mm_storeu_si128((void *)o, q04), _mm_storeu_si128((void *)d, q05);
    _mm_storeu_si128((void *)at, at0), _mm_storeu_si128((void *)root, first & 1 ? at0 : at1);
    (void)at2;
    sessions++;
    assert((c[0] & 0xffff4f) == 0x00030207 && (how[1] & ~0x22u) == 0x50400400 && how[0] == (c[0] ^ 0x600) && c[1] == (how[1] | 0x55000));
    assert(root[1] >> 28 == 1 && !root[2] && !root[3] && c[2] == c[0] >> 24 << 16);
    struct shot s = {{dfloat(o[0]), dfloat(o[1]), dfloat(o[2])}, {dfloat(d[0]), dfloat(d[1]), dfloat(d[2])}, dfloat(o[3]), c[0] >> 24};
    const double tmax = dfloat(d[3]);
    n_met = 0;
    ttu_node((uint64_t)(root[1] & 0xfffffff) << 32 | root[0], &s, 0, 0);
    const int ask = how[1] >> 1 & 1;
    int64_t pick = -1;
    for (uint32_t i = first & 1 ? 0 : at[0]; i < n_met; i++) {
        if (!met[i].box && !(met[i].t > s.tmin && met[i].t < tmax)) continue;
        if (met[i].box || ask || c[0] & 0x80) {
            pick = i;
            break;
        }
        if (pick < 0 || met[i].t < met[pick].t) pick = i;
    }
    memset(a, 0, sizeof *a);
    a->hit = _mm_set1_epi32(-1);
    if (pick < 0) return;
    if (ask && !met[pick].box) met[pick].hit[1] |= 1u << 31;
    a->hit = _mm_loadu_si128((void *)met[pick].hit);
    a->place = _mm_setr_epi32(0, (int)met[pick].instance, 0, 0);
    if (ask || met[pick].box) {
        a->to[0] = _mm_setr_epi32((int)pick + 1, 0x02400800, 0, 0);
        a->to[1] = _mm_loadu_si128((void *)root);
    }
}
/* ---- RDNA4's ray accelerators, as Mesa's RADV uses them ---- */
static uint32_t amd_bits(const uint32_t *w, uint32_t at, uint32_t n) {
    uint64_t x = w[at / 32];
    if (at / 32 < 31) x |= (uint64_t)w[at / 32 + 1] << 32;
    return (uint32_t)(x >> (at & 31) & ((1ull << n) - 1));
}
/* whether the ray goes through child `c` of a grid, and where its middle is */
static int amd_box(const uint32_t *start, uint32_t exponents, const uint32_t *c, const double *o, const double *d, double most, double *middle) {
    const uint32_t q[6] = {c[0] & 4095, c[0] >> 12 & 4095, c[1] & 4095, c[1] >> 12 & 4095, c[2] & 4095, c[2] >> 12 & 4095};
    if (q[0] > q[3]) return 0; /* no child */
    double t0 = 0, t1 = INFINITY;
    int out = 0;
    for (int k = 0; k < 3; k++) {
        const double step = ldexp(1, (int)(exponents >> (8 * k) & 255) - 127 - 12), from = dfloat(start[k]);
        const double lo = from + q[k] * step - o[k], hi = from + (q[3 + k] + 1) * step - o[k];
        if (d[k] == 0) out |= lo > 0 || hi < 0;
        else t0 = fmax(t0, fmin(lo / d[k], hi / d[k])), t1 = fmin(t1, fmax(lo / d[k], hi / d[k]));
    }
    *middle = t0 + t1; /* whatever the ray's length is: RADV relies on the same order when it comes back to a node */
    return !out && t0 <= t1 + 1e-6 * fabs(t1) && t0 <= most;
}
static void amd_triangle(const float (*c)[3], const double *o, const double *d, uint32_t number, uint32_t *to) {
    seen_triangles++;
    to[0] = 0x7f800000u; /* past it */
    double v[3][3], x[3];
    for (int k = 0; k < 9; k++) v[k / 3][k % 3] = (double)c[k / 3][k % 3] - o[k % 3];
    ttu_cross(v[2], v[0], x);
    const double b1 = ttu_dot(d, x);
    ttu_cross(v[0], v[1], x);
    const double b2 = ttu_dot(d, x);
    ttu_cross(v[1], v[2], x);
    const double b0 = ttu_dot(d, x), sum = b0 + b1 + b2;
    if (sum == 0 || !(fmin(fmin(b0, b1), b2) >= 0 || fmax(fmax(b0, b1), b2) <= 0)) return;
    to[0] = bits_of((b0 * ttu_dot(v[0], d) + b1 * ttu_dot(v[1], d) + b2 * ttu_dot(v[2], d)) / sum / ttu_dot(d, d));
    to[1] = bits_of(fabs(b1 / sum)), to[2] = bits_of(fabs(b2 / sum)) | 1u << 31, to[3] = number << 1 | (sum > 0);
}
struct amd_answer { __m128i m[5]; };
void ray_node(struct amd_answer *a, __m128i base, __m128i origin, __m128i direction, uint32_t node) __asm__("air2nir.ray_node");
void ray_node(struct amd_answer *a, __m128i base, __m128i origin, __m128i direction, uint32_t node) {
    uint32_t b[4], ow[4], dw[4], r[16];
    _mm_storeu_si128((void *)b, base), _mm_storeu_si128((void *)ow, origin), _mm_storeu_si128((void *)dw, direction);
    double o[3], d[3];
    for (int k = 0; k < 3; k++) o[k] = dfloat(ow[k]), d[k] = dfloat(dw[k]), r[10 + k] = ow[k], r[13 + k] = dw[k];
    sessions++;
    const uint64_t root = ((uint64_t)b[1] << 32 | b[0]) & ((1ull << 54) - 1);
    const uint32_t *w = (const void *)(uintptr_t)((root + (node & ~15u)) << 3), kind = node & 15;
    assert(!((uintptr_t)w & 127));
    for (int k = 0; k < 10; k++) r[k] = 0xdeadbeefu;
    if (kind == 5) {
        seen_nodes++;
        assert(w[7] == 0x7f);
        uint32_t inner = w[0], leaf = w[1], n = 0;
        double middle[8];
        for (int k = 0; k < 8; k++) r[k] = 0xffffffffu;
        for (uint32_t i = 0; i <= w[6] >> 28; i++) {
            const uint32_t *c = w + 8 + 3 * i, is = c[2] >> 24 & 15;
            double at;
            const uint32_t id = (is == 5 ? inner : leaf) | is;
            *(is == 5 ? &inner : &leaf) += (c[2] >> 28) * 16;
            if (!(c[1] >> 24 & b[2]) || !amd_box(w + 3, w[6], c, o, d, dfloat(b[3]), &at)) continue;
            uint32_t k = n++;
            for (; k && middle[k - 1] > at; k--) middle[k] = middle[k - 1], r[k] = r[k - 1];
            middle[k] = at, r[k] = id;
        }
    } else if (kind == 6) {
        double in_o[3], in_d[3], at;
        for (int k = 0; k < 3; k++) {
            in_o[k] = dfloat(w[4 * k + 3]), in_d[k] = 0;
            for (int m = 0; m < 3; m++) in_o[k] += dfloat(w[4 * k + m]) * o[m], in_d[k] += dfloat(w[4 * k + m]) * d[m];
            r[10 + k] = bits_of(in_o[k]), r[13 + k] = bits_of(in_d[k]);
        }
        assert(w[19] >> 28 == 0 && w[22] >> 24 == 5);
        r[2] = w[12], r[3] = w[13], r[6] = w[15];
        r[7] = amd_box(w + 16, w[19], w + 20, in_o, in_d, dfloat(b[3]), &at) ? 5 : 0xffffffffu;
    } else {
        assert(!kind);
        uint32_t at = 52;
        assert(amd_bits(w, 28, 3) == 0 && amd_bits(w, 42, 10) == 704 && amd_bits(w, 995, 1));
        float v[6][3];
        for (int k = 0; k < 18; k++, at += 32) {
            const uint32_t x = amd_bits(w, at, 32);
            memcpy(&v[k / 3][k % 3], &x, 4);
        }
        uint32_t c[6];
        for (uint32_t k = 0; k < 3; k++) c[k] = amd_bits(w, 1012 + 4 * k, 4), c[3 + k] = amd_bits(w, 998 + 4 * k, 4);
        if (c[0] == 15) {
            assert(c[1] == 15 && !amd_bits(w, 0, 20));
            r[1] = 1u << 31, r[3] = amd_bits(w, 704, 28) << 1;
        } else {
            assert(amd_bits(w, 0, 20) == 0x7fff);
            r[4] = 0x7f800000u;
            const float one[3][3] = {{v[c[0]][0], v[c[0]][1], v[c[0]][2]}, {v[c[1]][0], v[c[1]][1], v[c[1]][2]}, {v[c[2]][0], v[c[2]][1], v[c[2]][2]}};
            const float two[3][3] = {{v[c[3]][0], v[c[3]][1], v[c[3]][2]}, {v[c[4]][0], v[c[4]][1], v[c[4]][2]}, {v[c[5]][0], v[c[5]][1], v[c[5]][2]}};
            r[1] = r[2] = r[5] = r[6] = 0;
            amd_triangle(one, o, d, amd_bits(w, 704, 28), r);
            if (c[3] | c[4] | c[5]) amd_triangle(two, o, d, amd_bits(w, 732, 28), r + 4);
        }
    }
    a->m[0] = _mm_loadu_si128((void *)r), a->m[1] = _mm_loadu_si128((void *)(r + 4)), a->m[2] = _mm_setr_epi32((int)r[8], (int)r[9], 0, 0);
    a->m[3] = _mm_setr_epi32((int)r[10], (int)r[11], (int)r[12], 0), a->m[4] = _mm_setr_epi32((int)r[13], (int)r[14], (int)r[15], 0);
}
/* The stack: how many entries (5 bits), how many of them are from outside of the instance (5), where the oldest is (4) */
static uint32_t amd_stack[16], amd_room = 16, amd_lost;
uint32_t ray_stack_start(void) __asm__("air2nir.ray_stack_start");
uint32_t ray_stack_start(void) { return 3u << 15; }
__m128i ray_stack(uint32_t s, uint32_t last, __m128i lo, __m128i hi) __asm__("air2nir.ray_stack");
__m128i ray_stack(uint32_t s, uint32_t last, __m128i lo, __m128i hi) {
    enum { HAS_BLAS = 1 << 29, OVERFLOW_ = 1 << 30 };
    uint32_t in[8], use[8], n = 0, count = s & 31, outer = s >> 5 & 31, first = s >> 10 & 15, flags = s & 0xe0000000u;
    assert((s & 0x1fffffff) >> 15 == 3);
    _mm_storeu_si128((void *)in, lo), _mm_storeu_si128((void *)(in + 4), hi);
    if (flags >> 31) flags &= OVERFLOW_;
    int on = last == 0xffffffffu;
    for (int i = 0; i < 8; i++) {
        if (in[i] == 0xfffffff9u) n = 0, on = 1;
        else if (in[i] == 0xffffffffu) continue;
        else if (on) use[n++] = in[i];
        else on = in[i] == last;
    }
    if (n && use[0] == 5) flags |= HAS_BLAS, outer = count;
    for (uint32_t i = n; i-- > 1;) {
        assert(use[i] != 0xdeadbeefu);
        if (count == amd_room) first = (first + 1) & 15, count--, outer -= outer != 0, flags |= OVERFLOW_, amd_lost++;
        amd_stack[(first + count++) & 15] = use[i];
    }
    uint32_t next = n ? use[0] : 0xffffffffu;
    if (!n) {
        if (flags & HAS_BLAS && count == outer && count) flags |= 1u << 31;
        if (count) next = amd_stack[(first + --count) & 15];
        else if (!(flags & OVERFLOW_)) next = 0xfffffffeu;
    }
    assert(next != 0xdeadbeefu);
    return _mm_setr_epi32((int)(flags | 3u << 15 | first << 10 | outer << 5 | count), (int)next, 0, 0);
}
/* AIR's own functions that the kernels call */
typedef float v4 __attribute__((vector_size(16)));
float air_dot(v4 a, v4 b) __asm__("air.dot.v3f32");
float air_dot(v4 a, v4 b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
float air_fmax(float a, float b) __asm__("air.fmax.f32");
float air_fmax(float a, float b) { return fmaxf(a, b); }
float air_sqrt(float a) __asm__("air.sqrt.f32");
float air_sqrt(float a) { return sqrtf(a); }
void closest(const void *a, const void *b, const void *rays, void *hits, const void *both, uint32_t i);
void settings(const void *as, const void *rays, void *hits, const void *settings, uint32_t i);
void judged(const void *as, const void *rays, void *hits, const void *settings, uint32_t i, const void *table);

/* ---- the scenes ---- */
#define ARENA_BYTES (32u << 20)
static uint8_t req[1 << 16];
static uint32_t len;
static void *add(uint32_t type, size_t n) {
    struct ma_cmd *c = memset(req + len, 0, n);
    *c = (struct ma_cmd){type, (uint32_t)n};
    len += (uint32_t)((n + 7) & ~7ul);
    return c;
}
static uint32_t rnd(uint32_t n) { return (uint32_t)(((uint64_t)rand() * n) / ((uint64_t)RAND_MAX + 1)); }
#define RAYS_ID(shape) ((uint64_t)(shape))
#include "app_rays.h"

static struct wf_rays_shape shapes[SHAPES];
static void *put(struct wf_rays_bytes *b, void (*place)(void *, uint64_t), void *of) {
    uint8_t *to = aligned_alloc(128, (b->size + 127) & ~127ull);
    place(of, (uintptr_t)to);
    memcpy(to, b->p, b->size);
    free(b->p);
    return to;
}
static void place_shape(void *p, uint64_t at) { wf_rays_primitive_place(p, at); }
static void place_scene(void *p, uint64_t at) { wf_rays_scene_place(p, at); }
static int make_shape(struct wf_rays_shape *s, const uint8_t *mem, const struct ma_rays_build *b) {
    const struct ma_rays_geometry *g = (const void *)(b + 1);
    struct wf_rays_geometry_in in[4];
    memset(in, 0, sizeof in);
    for (uint32_t i = 0; i < b->count; i++)
        in[i] = (struct wf_rays_geometry_in){
            .boxes = (int)g[i].boxes, .opaque = (int)g[i].opaque, .count = g[i].count, .vertices = mem + g[i].vertices.offset, .vertex_count = ~0u,
            .stride = g[i].stride ? g[i].stride : g[i].format == 27 ? 8 : 12, .format = g[i].format,
            .indices = g[i].indices.id ? mem + g[i].indices.offset : NULL, .wide = (int)g[i].index_wide,
            .transform = g[i].transform.id ? (const void *)(mem + g[i].transform.offset) : NULL, .table_offset = g[i].table_offset,
            .data = g[i].data.id ? mem + g[i].data.offset : NULL, .data_stride = g[i].data_stride ? g[i].data_stride : g[i].data_size,
            .data_size = g[i].data_size};
    struct wf_rays_primitive p;
    const char *wrong = wf_rays_primitive_make(&p, in, b->count);
    if (wrong) return printf("a shape: %s\n", wrong), 1;
    const uint64_t at = (uintptr_t)put(&p.bytes, place_shape, &p);
    *s = (struct wf_rays_shape){.geometries = at + p.geometries, .count = p.count, .table_offset = p.table_offset, .flags = p.flags,
                                .opaque = p.opaque, .box = p.box};
    for (int k = 0; k < 2; k++) s->roots[k] = p.roots[k] == UINT64_MAX ? 0 : at + p.roots[k];
    return 0;
}
/* a structure as kernels get it */
static struct wf_rays_head *make_scene(const struct wf_rays_instance_in *in, uint32_t n) {
    struct wf_rays_scene s;
    const char *wrong = wf_rays_scene_make(&s, in, n);
    if (wrong) return printf("a scene: %s\n", wrong), NULL;
    struct wf_rays_head *h = aligned_alloc(64, sizeof *h);
    put(&s.bytes, place_scene, &s);
    *h = s.head;
    return h;
}
static struct wf_rays_head *alone(uint32_t shape) {
    const struct wf_rays_instance_in in = wf_rays_alone(&shapes[shape]);
    return make_scene(&in, 1);
}
static uint32_t soup_or_mesh(uint32_t i) { return i & 1 ? MESH : SOUP; }

#include "test_moving.h"

int main(int argc, char **argv) {
    if (argc < 3) return 2;
    if (argc > 3) wf_rays_amd = 1, amd_room = (uint32_t)atoi(argv[3]); /* RDNA4, with stacks of so many entries */
    setvbuf(stdout, NULL, _IOLBF, 0);
    srand((unsigned)atoi(argv[1]));
    const int rounds = atoi(argv[2]);
    uint8_t *mem = calloc(1, ARENA_BYTES);
    at_geometry = AT_GEOMETRY;
    soup(mem), balls(mem), mesh(mem), small(mem);
    for (uint32_t at = 0; at < len;) {
        const struct ma_rays_build *b = (const void *)(req + at);
        if (b->h.type == MA_RAYS_BUILD && make_shape(&shapes[b->id - AS], mem, b)) return 1;
        at += (b->h.len + 7) & ~7u;
    }
    struct wf_rays_head *const one[2] = {alone(SOUP), alone(MESH)};
    uint32_t table[(WF_RAYS_TABLE_ENTRIES + 4 * TABLE_ENTRIES) / 4] = {0};
    const uint64_t spheres = (uintptr_t)(mem + AT_SPHERES);
    memcpy(table, &spheres, 8);
    for (uint32_t i = 0; i < TABLE_ENTRIES; i++) table[WF_RAYS_TABLE_ENTRIES / 4 + i] = 1 + (i & 1); /* even, ball */
    struct settings *w = (void *)(mem + AT_SETTINGS), now;
    int failed = 0;
    for (int round = 0; round < rounds; round++) {
        aim(mem, 4);
        *(uint32_t *)w = 1;
        memset(mem + AT_HITS, 0, RAYS * sizeof(struct hit));
        for (uint32_t i = 0; i < RAYS; i++) closest(one[0], one[1], mem + AT_RAYS, mem + AT_HITS, w, i);
        failed += check("two structures", mem, soup_or_mesh, &plain, 0);
        scatter((uint32_t)round & 1);
        struct wf_rays_instance_in in[INSTANCES];
        for (uint32_t i = 0; i < INSTANCES; i++) {
            /* more than 8 masks in some rounds: two of its bits are then one instance's */
            if (round % 4 == 3) inst[i].mask = 1u << rnd(8) | 1u << rnd(8);
            in[i] = (struct wf_rays_instance_in){.mask = inst[i].mask, .options = inst[i].options, .user_id = inst[i].user,
                                                 .table_offset = 2 * (inst[i].shape % 3), .shape = &shapes[inst[i].shape]};
            memcpy(in[i].to_world, inst[i].m, 48);
        }
        struct wf_rays_head *top = make_scene(in, INSTANCES);
        for (int k = 0; k < 2; k++) {
            aim(mem, 8);
            now = *w = round ? (struct settings){rnd(2), rnd(3), rnd(4) ? 0 : 1u << rnd(2), rnd(3) ? 0 : 1 + rnd(2), rnd(3) ? 0 : 1 + rnd(2),
                                                 rnd(3) ? 255 : rnd(256), !rnd(5)} : plain;
            memset(mem + AT_HITS, 0, RAYS * sizeof(struct hit));
            for (uint32_t i = 0; i < RAYS; i++) {
                if (k) judged(top, mem + AT_RAYS, mem + AT_HITS, w, i, table);
                else settings(top, mem + AT_RAYS, mem + AT_HITS, w, i);
            }
            if (!check(k ? "functions in a table" : "an intersector", mem, NULL, &now, TRANSFORMS | (k ? QUERY : 0))) continue;
            failed++;
            printf("   round %d, winding %u, cull %u, geometry %u, opacity %u, forced %u, mask %x, any %u\n", round, now.winding, now.cull,
                   now.geometry_cull, now.opacity_cull, now.opacity, now.mask, now.any);
        }
    }
    failed += m_test(4 * rounds);
    if (wf_rays_amd) printf("stacks of %u: %u entries lost; ", amd_room, amd_lost);
    printf("seed %s: %llu questions to the cores, %.1f nodes and %.1f triangles each: %s\n", argv[1], (unsigned long long)sessions,
           (double)seen_nodes / sessions, (double)seen_triangles / sessions, failed ? "FAIL" : "PASS");
    return failed != 0;
}
