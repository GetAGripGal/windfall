/*
 * SPDX-License-Identifier: MIT
 * What the cards' ray tracing units can't meet by themselves: curves, and triangles and instances that move. In a scene's tree there is a box
 * for each of them, and when a ray goes through that, the kernel calls one of these functions. air_rays_nv.cpp puts them into kernels as
 * LLVM text, ray_shapes.inc, which compiler/ray_shapes.sh makes of this file. metal/test_shapes.c tests them on the CPU.
 */
#include "rays_nvidia.h"

#ifdef RAY_SHAPES_HOST
#include <math.h>
#define GPU
#define FN static
#define NAME(x)
#define SQRT sqrtf
#else
#define GPU __attribute__((address_space(1)))
#define FN __attribute__((visibility("hidden")))
#define NAME(x) __asm__(x)
float SQRT(float) NAME("air.sqrt.f32");
#endif
#define INLINE static inline __attribute__((always_inline))
typedef float vec4 __attribute__((ext_vector_type(4)));
typedef float vec3 __attribute__((ext_vector_type(3)));

INLINE float dot(vec3 a, vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
INLINE vec3 cross(vec3 a, vec3 b) { return a.yzx * b.zxy - a.zxy * b.yzx; }
INLINE float least(float a, float b) { return a < b ? a : b; }
INLINE float most(float a, float b) { return a > b ? a : b; }
INLINE float size(float a) { return a < 0 ? -a : a; }
INLINE float within(float x, float lo, float hi) { return least(most(x, lo), hi); }

/* Where a time is among `keys` of them: the first of two, and how far on to the next. False if it's outside and that makes things vanish. */
struct when { uint32_t key; float part; };
INLINE int find_time(struct when *w, GPU const struct wf_rays_motion *m, float time) {
    const uint32_t keys = m->keys;
    if (keys < 2) return w->key = 0, w->part = 0, 1;
    const float last = (float)(keys - 1), at = (time - m->start) * m->scale;
    if (at < 0 && m->flags & WF_RAYS_VANISH_BEFORE) return 0;
    if (at > last && m->flags & WF_RAYS_VANISH_AFTER) return 0;
    const float x = within(at, 0, last);
    const uint32_t k = (uint32_t)x;
    w->key = k < keys - 2 ? k : keys - 2;
    w->part = x - (float)w->key;
    return 1;
}

/* The ray in the space of an instance that moves: its matrix at that time, turned round */
struct wf_ray { vec3 o, d; };
FN int wf_ray_moved(GPU const struct wf_rays_record *r, float time, const float *from, float *to) NAME("air2nir.ray_moved");
FN int wf_ray_moved(GPU const struct wf_rays_record *r, float time, const float *from, float *to) {
    struct when w;
    if (!find_time(&w, &r->motion, time)) return 0;
    GPU const vec4 *a = (GPU const vec4 *)r->motion.data + 3 * w.key;
    vec4 row[3];
    for (int i = 0; i < 3; i++) row[i] = a[i];
    if (r->motion.keys > 1)
        for (int i = 0; i < 3; i++) row[i] += (a[3 + i] - row[i]) * w.part;
    const vec3 x = row[0].xyz, y = row[1].xyz, z = row[2].xyz, yz = cross(y, z), zx = cross(z, x), xy = cross(x, y);
    const float whole = dot(x, yz);
    if (whole == 0) return 0;
    const float over = 1 / whole;
    const vec3 o = {from[0] - row[0].w, from[1] - row[1].w, from[2] - row[2].w}, d = {from[3], from[4], from[5]};
    const vec3 oo = (yz * o.x + zx * o.y + xy * o.z) * over, dd = (yz * d.x + zx * d.y + xy * d.z) * over;
    to[0] = oo.x, to[1] = oo.y, to[2] = oo.z, to[3] = dd.x, to[4] = dd.y, to[5] = dd.z;
    return 1;
}

/* a curve's place and radius, c[0] + c[1] u + c[2] u^2 + c[3] u^3, and what comes of it */
struct curve { vec4 c[4]; };
INLINE vec4 at(const struct curve *c, float u) { return c->c[0] + u * (c->c[1] + u * (c->c[2] + u * c->c[3])); }
INLINE vec4 slope(const struct curve *c, float u) { return c->c[1] + u * (2 * c->c[2] + 3 * u * c->c[3]); }
INLINE vec4 bend(const struct curve *c, float u) { return 2 * c->c[2] + 6 * u * c->c[3]; }

/* A flat curve always faces the ray: it's hit where its middle comes nearest to the ray, if that is within its radius. */
INLINE int flat(const struct curve *c, vec3 d, float from, float to, float tmin, float *t, float *u) {
    const vec4 a = at(c, from), b = at(c, to), da = slope(c, from), db = slope(c, to);
    /* how the square of the distance to the ray changes along the curve */
    float lo = from, hi = to, flo = dot(a.xyz, da.xyz) - dot(a.xyz, d) * dot(da.xyz, d), fhi = dot(b.xyz, db.xyz) - dot(b.xyz, d) * dot(db.xyz, d);
    if (!(flo <= 0 && fhi > 0)) return 0;
    float x = from;
    vec4 p = a;
    for (int i = 0; i < 5; i++) {
        x = within(lo + (hi - lo) * (flo / (flo - fhi)), lo, hi);
        p = at(c, x);
        const vec4 dp = slope(c, x);
        const float f = dot(p.xyz, dp.xyz) - dot(p.xyz, d) * dot(dp.xyz, d);
        /* a side that stays twice counts half, or it would stay for ever */
        if (f <= 0) lo = x, flo = f, fhi *= 0.5f;
        else hi = x, fhi = f, flo *= 0.5f;
    }
    const float along = dot(p.xyz, d);
    const vec3 off = p.xyz - along * d;
    if (dot(off, off) > p.w * p.w || !(along >= tmin && along < *t)) return 0;
    *t = along, *u = x;
    return 1;
}
/* A round curve is all circles around its middle, each upright on it. First the ray meets a cylinder, then Newton's method leads from there to
 * the place on the ray, t, and on the curve, u, where the circle is met. */
INLINE int round_(const struct curve *c, vec3 d, vec4 a, vec4 b, float from, float to, float tmin, float *t, float *u) {
    const vec3 axis = b.xyz - a.xyz;
    const float length = dot(axis, axis);
    /* across the axis: the ray is q + s e */
    const float over = length > 0 ? 1 / length : 0, qa = -dot(a.xyz, axis) * over, ea = dot(d, axis) * over;
    const vec3 q = -a.xyz - qa * axis, e = d - ea * axis;
    const float ee = dot(e, e), nearest = ee > 1e-12f ? -dot(q, e) / ee : 0;
    /* as wide as the curve is where the ray comes nearest. A little in front of that place even if the cylinder is missed: Newton's method needs
     * a slope */
    const float r = a.w + (b.w - a.w) * within(qa + nearest * ea, 0, 1);
    const vec3 n = q + nearest * e;
    float s = nearest - (ee > 1e-12f ? SQRT(most(r * r - dot(n, n), 0.04f * r * r) / ee) : 0);
    float x = from + (to - from) * within(qa + s * ea, 0, 1);
    if (!(size(qa + s * ea - 0.5f) < 2)) s = dot(at(c, x).xyz, d) - at(c, x).w; /* along the curve more than across */
    float far = 1;
    for (int i = 0; i < 6; i++) {
        const vec4 p = at(c, x), dp = slope(c, x), ddp = bend(c, x);
        const vec3 v = s * d - p.xyz;
        const float f = dot(v, dp.xyz), g = dot(v, v) - p.w * p.w;
        const float fx = dot(v, ddp.xyz) - dot(dp.xyz, dp.xyz), fs = dot(d, dp.xyz), gx = -2 * (f + p.w * dp.w), gs = 2 * dot(d, v);
        const float whole = fx * gs - fs * gx;
        if (whole == 0) return 0;
        const float dx = (fs * g - gs * f) / whole, ds = (gx * f - fx * g) / whole;
        x = within(x + dx, from - 0.25f, to + 0.25f), s += ds;
        far = most(size(dx), size(ds) * (p.w > 0 ? 1 / p.w : 0));
    }
    if (!(far < 1e-3f) || !(x >= 0 && x <= 1) || !(s >= tmin && s < *t)) return 0;
    /* only from outside */
    const vec4 p = at(c, x), dp = slope(c, x), ddp = bend(c, x);
    const vec3 v = s * d - p.xyz;
    if (dot(d, v * (dot(dp.xyz, dp.xyz) - dot(v, ddp.xyz)) - dp.xyz * (p.w * dp.w)) >= 0) return 0;
    *t = s, *u = x;
    return 1;
}

/* What the ray meets of a shape, `prim` in the geometry g: 0, or WF_RAYS_HIT_... with t, u, v in `to`, for a triangle with 4 if it's from the
 * front as Metal means it without settings. ray: origin, direction. */
FN uint32_t wf_ray_shape(GPU const struct wf_rays_geometry *g, uint32_t prim, float time, const float *ray, float tmin, float tmax, float *to) NAME("air2nir.ray_shape");
FN uint32_t wf_ray_shape(GPU const struct wf_rays_geometry *g, uint32_t prim, float time, const float *ray, float tmin, float tmax, float *to) {
    struct when w;
    if (!find_time(&w, &g->motion, time)) return 0;
    const uint32_t flags = g->flags;
    const vec3 o = {ray[0], ray[1], ray[2]}, d = {ray[3], ray[4], ray[5]};
    /* a triangle's corners, or a curve's c[] */
    GPU const vec4 *a = (GPU const vec4 *)g->motion.data + 4 * (prim * g->motion.keys + w.key);
    struct curve c;
    for (int i = 0; i < 4; i++) c.c[i] = a[i];
    if (g->motion.keys > 1)
        for (int i = 0; i < 4; i++) c.c[i] += (a[4 + i] - c.c[i]) * w.part;
    if (!(flags & WF_RAYS_GEOMETRY_CURVES)) {
        const vec3 v0 = c.c[0].xyz - o, v1 = c.c[1].xyz - o, v2 = c.c[2].xyz - o;
        const float b0 = dot(d, cross(v1, v2)), b1 = dot(d, cross(v2, v0)), b2 = dot(d, cross(v0, v1)), sum = b0 + b1 + b2;
        if (sum == 0 || !(least(least(b0, b1), b2) >= 0 || most(most(b0, b1), b2) <= 0)) return 0;
        const float over = 1 / sum;
        const vec3 n = cross(v1 - v0, v2 - v0);
        const float dn = dot(d, n), t = dn != 0 ? dot(v0, n) / dn : tmax;
        if (!(t > tmin && t < tmax)) return 0;
        to[0] = t, to[1] = b1 * over, to[2] = b2 * over;
        return WF_RAYS_HIT_TRIANGLE | (sum > 0 ? 0 : WF_RAYS_HIT_FRONT);
    }
    /* Lengths along a ray of length 1, from where it's nearest to the curve: small numbers keep their places */
    const float dd = dot(d, d), root = SQRT(dd), over = 1 / root;
    const vec3 way = d * over;
    const vec3 middle = c.c[0].xyz + 0.5f * (c.c[1].xyz + 0.5f * (c.c[2].xyz + 0.5f * c.c[3].xyz));
    const float base = dot(middle - o, way);
    c.c[0].xyz -= o + base * way;
    const uint32_t parts = flags & WF_RAYS_GEOMETRY_STRAIGHT ? 1 : 8;
    const float step = 1 / (float)parts, before = tmin * root - base;
    float t = tmax * root - base, u = 0;
    int hit = 0;
    vec4 p = c.c[0], f = bend(&c, 0);
    for (uint32_t i = 0; i < parts; i++) {
        const float from = (float)i * step, to_ = from + step;
        const vec4 q = at(&c, to_), g_ = bend(&c, to_);
        /* no point of this part is further from the straight line than that */
        const float off = SQRT(most(dot(f.xyz, f.xyz), dot(g_.xyz, g_.xyz))) * step * step * 0.125f;
        const float reach = most(p.w, q.w) + most(size(f.w), size(g_.w)) * step * step * 0.125f + off;
        const vec3 a_ = p.xyz - dot(p.xyz, way) * way, b_ = q.xyz - dot(q.xyz, way) * way, e = b_ - a_;
        const float ee = dot(e, e);
        const vec3 near = a_ + within(ee > 0 ? -dot(a_, e) / ee : 0, 0, 1) * e;
        if (dot(near, near) <= reach * reach)
            hit |= flags & WF_RAYS_GEOMETRY_FLAT ? flat(&c, way, from, to_, before, &t, &u) : round_(&c, way, p, q, from, to_, before, &t, &u);
        p = q, f = g_;
    }
    if (!hit) return 0;
    to[0] = (t + base) * over, to[1] = u, to[2] = 0;
    return WF_RAYS_HIT_CURVE;
}
