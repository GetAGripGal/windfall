/*
 * SPDX-License-Identifier: MIT
 * Part of test_rays.c: random scenes with curves and with things that move (renderer/test/app_motion.metal). What the kernels meet is compared
 * with a search through all primitives of all instances, which looks at shapes with ray_shapes.c too: that has a test of its own (test_shapes.c).
 */
void curves(const void *as, const void *rays, void *hits, const void *settings, const void *table, uint32_t i);
void moving(const void *as, const void *rays, void *hits, const void *settings, const void *table, const void *times, uint32_t i);
_Bool air_any(__m128i a) __asm__("air.any.v3i1");
_Bool air_any(__m128i a) { return _mm_movemask_epi8(_mm_slli_epi32(a, 31)) & 0xfff; }
float air_fast_fmax(float a, float b) __asm__("air.fast_fmax.f32");
float air_fast_fmax(float a, float b) { return fmaxf(a, b); }
float air_fast_sqrt(float a) __asm__("air.fast_sqrt.f32");
float air_fast_sqrt(float a) { return sqrtf(a); }

enum { M_SHAPES = 6, M_INSTANCES = 40, M_RAYS = 1500, M_PRIMS = 60, M_KEYS = 3, M_GEOMETRIES = 2 };
struct m_hit { uint32_t type; float t; uint32_t primitive, geometry, instance, user; float bary[2]; uint32_t front; float curve; uint32_t seen; float last; };
struct m_ray { float o[3], tmin, d[3], tmax; };
struct m_settings { uint32_t geometry_cull, opacity, mask, any; };
static struct { struct wf_rays_geometry_in g[M_GEOMETRIES]; uint32_t count; float (*states)[4]; } m_shape[M_SHAPES];
static float m_balls[M_PRIMS][4];
static struct wf_rays_instance_in m_in[M_INSTANCES];

static float *m_points(uint32_t n, float reach, float step) { /* in rows of four */
    float *v = malloc(n * 16 * sizeof *v);
    for (uint32_t i = 0; i < n; i++)
        for (int k = 0; k < 4; k++) v[4 * i + k] = k == 3 ? f(.02, .12) : i % 8 && step > 0 ? v[4 * i + k - 4] + f(-step, step) : f(-reach, reach);
    return v;
}
static struct wf_rays_states m_states(void) {
    const float start = f(-.2, .4);
    return (struct wf_rays_states){2 + rnd(M_KEYS - 1), rnd(4), start, start + f(.3, .8)};
}
static void m_geometry(struct wf_rays_geometry_in *g, int kind, int moves) { /* 0 triangles, 1 curves, 2 balls */
    const struct wf_rays_states states = moves ? m_states() : (struct wf_rays_states){0};
    const uint32_t keys = moves ? states.count : 1;
    const uint8_t **all = calloc(2 * M_KEYS, sizeof *all);
    *g = (struct wf_rays_geometry_in){.count = M_PRIMS, .stride = 16, .format = 30, .opaque = kind != 2 && rnd(2), .table_offset = (uint32_t)kind,
                                      .states = states, .moves = moves ? all : NULL};
    for (uint32_t key = 0; key < keys; key++) {
        float *v = m_points(M_PRIMS * 5, 1.5, kind == 1 ? .5 : 0);
        for (uint32_t i = 0; key && i < M_PRIMS * 5 * 4; i++)
            if (i % 4 < 3) v[i] = ((const float *)(const void *)all[0])[i] + f(-.5, .5);
        all[key] = (const void *)v, all[keys + key] = (const void *)(v + 3);
        if (kind != 2) continue;
        /* boxes: those of the balls, which move along x by the time */
        float *b = malloc(M_PRIMS * 32);
        for (uint32_t i = 0; i < M_PRIMS; i++)
            for (int k = 0; k < 3; k++) {
                b[8 * i + k] = m_balls[i][k] - m_balls[i][3] - .001f - (k ? 0 : .11f);
                b[8 * i + 3 + k] = m_balls[i][k] + m_balls[i][3] + .001f + (k ? 0 : 1.11f);
            }
        all[key] = (const void *)b;
    }
    g->vertices = all[0], g->radii = all[keys], g->radius_stride = 16, g->vertex_count = M_PRIMS * 5;
    if (kind == 1) {
        g->curves = 1, g->flat = (int)rnd(2), g->basis = rnd(4), g->points = g->basis == 2 ? 2 : g->basis == 1 ? 4 : 3 + rnd(2);
        uint32_t *x = malloc(M_PRIMS * 4);
        for (uint32_t i = 0; i < M_PRIMS; i++) x[i] = i * 4 + rnd(2);
        g->indices = (const void *)x, g->wide = 1;
    } else if (kind == 2) {
        g->boxes = 1, g->stride = 32;
    }
}
/* whether an instance is pressed nearly flat at some time: what is met in there depends on the last bits of single precision */
static int m_flat(const float *m, uint32_t keys) {
    for (uint32_t at = 0; at <= 16 * (keys - 1); at++) {
        const uint32_t key = at / 16 < keys - 1 ? at / 16 : keys - 1, next = key + 1 < keys ? key + 1 : key;
        double c[3][3], x[3];
        for (int k = 0; k < 9; k++) c[k / 3][k % 3] = m[12 * key + k] + (m[12 * next + k] - m[12 * key + k]) * (at - 16. * key) / 16;
        ttu_cross(c[0], c[1], x);
        if (fabs(ttu_dot(x, c[2])) < .1) return 1;
    }
    return 0;
}
static int m_make(struct wf_rays_shape *s, uint32_t i) {
    struct wf_rays_primitive p;
    const char *wrong = wf_rays_primitive_make(&p, m_shape[i].g, m_shape[i].count);
    if (wrong) return printf("a shape: %s\n", wrong), 1;
    const uint64_t at = (uintptr_t)put(&p.bytes, place_shape, &p);
    *s = (struct wf_rays_shape){.geometries = at + p.geometries, .count = p.count, .table_offset = p.table_offset, .flags = p.flags,
                                .opaque = p.opaque, .box = p.box};
    for (int k = 0; k < 2; k++) s->roots[k] = p.roots[k] == UINT64_MAX ? 0 : at + p.roots[k];
    const struct wf_rays_instance_in in = wf_rays_alone(s);
    s->alone = make_scene(&in, 1)->root;
    return 0;
}
/* the nearest that counts */
static struct m_hit m_search(const struct m_ray *r, float time, const struct m_settings *w, const struct wf_rays_shape *shapes_) {
    struct m_hit best = {.t = INFINITY};
    float t = r->tmax;
    for (uint32_t i = 0; i < M_INSTANCES; i++) {
        const struct wf_rays_instance_in *in = &m_in[i];
        if (!(in->mask & w->mask)) continue;
        struct wf_rays_record one;
        memset(&one, 0, sizeof one);
        _Alignas(16) float rows[M_KEYS][3][4];
        const uint32_t keys = in->states.count > 1 ? in->states.count : 1;
        for (uint32_t key = 0; key < keys; key++)
            for (int k = 0; k < 12; k++) rows[key][k / 4][k & 3] = (in->states.count > 1 ? in->moves + 12 * key : in->to_world)[3 * (k & 3) + k / 4];
        one.motion = wf_rays_motion(&in->states, (uintptr_t)rows);
        one.motion.keys = keys;
        float ray[6];
        if (!wf_ray_moved(&one, time, (float[6]){r->o[0], r->o[1], r->o[2], r->d[0], r->d[1], r->d[2]}, ray)) continue;
        const uint32_t which = (uint32_t)(in->shape - shapes_);
        for (uint32_t gi = 0; gi < m_shape[which].count; gi++) {
            const struct wf_rays_geometry_in *g = &m_shape[which].g[gi];
            struct wf_rays_geometry of;
            memcpy(&of, (const struct wf_rays_geometry *)(uintptr_t)in->shape->geometries + gi, sizeof of);
            _Alignas(16) float still[4][4];
            for (uint32_t p = 0; p < g->count; p++) {
                uint32_t is = 0;
                float to[3] = {0};
                if (g->boxes) {
                    /* in single precision, as app_motion.metal does it */
                    float o[3], b = 0, a = 0, c = 0;
                    for (int k = 0; k < 3; k++) o[k] = ray[k] - m_balls[p][k] - (k ? 0 : time), a += ray[3 + k] * ray[3 + k], b += o[k] * ray[3 + k], c += o[k] * o[k];
                    c -= m_balls[p][3] * m_balls[p][3];
                    const float e = b * b - a * c, x = (-b - sqrtf(fmaxf(e, 0))) / a;
                    if (e >= 0 && x >= r->tmin && x < t) is = 2, to[0] = (float)x;
                } else {
                    struct rays_box b;
                    struct wf_rays_geometry now = of;
                    uint32_t at = p;
                    if (!(of.flags & WF_RAYS_GEOMETRY_SHAPES)) {
                        if (!wf_rays_shape_make(g, p, still, &b)) continue;
                        now.motion = (struct wf_rays_motion){.data = (uintptr_t)still, .keys = 1}, at = 0;
                    }
                    is = wf_ray_shape(&now, at, time, ray, r->tmin, t, to) & 3;
                }
                const uint32_t bit = is == 3 ? 4 : is;
                if (!is || bit & w->geometry_cull) continue;
                const int opaque = !w->opacity ? (int)of.flags & 1 : w->opacity == 1;
                if (is != 2 && !opaque && !((p + i) & 1)) continue;
                t = to[0];
                best = (struct m_hit){.type = is, .t = t, .primitive = p, .geometry = gi, .instance = i, .user = in->user_id, .bary = {to[1], to[2]}, .curve = to[1]};
            }
        }
    }
    return best;
}
static int m_test(int rounds) {
    int failed = 0;
    uint64_t kinds[4] = {0};
    for (int round = 0; round < rounds; round++) {
        const int moves = round & 1;
        struct wf_rays_shape shapes_[M_SHAPES];
        for (int i = 0; i < M_PRIMS; i++)
            for (int k = 0; k < 4; k++) m_balls[i][k] = k == 3 ? f(.05, .3) : f(-1.5, 1.5);
        for (uint32_t i = 0; i < M_SHAPES; i++) {
            m_shape[i].count = 1 + rnd(2);
            const int both = moves && rnd(2); /* a structure moves with all of its geometries, or stays */
            for (uint32_t k = 0; k < m_shape[i].count; k++) m_geometry(&m_shape[i].g[k], (int)rnd(moves ? 3 : 2), both);
            if (m_make(&shapes_[i], i)) return 1;
        }
        for (uint32_t i = 0; i < M_INSTANCES; i++) {
            struct wf_rays_instance_in *in = &m_in[i];
            *in = (struct wf_rays_instance_in){.mask = rnd(4) ? 255 : 1u << rnd(12), .user_id = 100 + i, .shape = &shapes_[rnd(M_SHAPES)]};
            if (moves && rnd(2)) in->states = m_states();
            float *m = calloc(M_KEYS, 48);
            do for (int k = 0; k < 12 * M_KEYS; k++)
                m[k] = k >= 12 ? m[k - 12] + f(-.2, .2) * (k % 12 >= 9 ? 5 : 1) : k >= 9 ? f(-6, 6) : (k % 4 ? 0 : 1) + f(-.6, .6);
            while (m_flat(m, in->states.count > 1 ? in->states.count : 1));
            memcpy(in->to_world, m, 48);
            in->moves = m;
        }
        struct wf_rays_head *top = make_scene(m_in, M_INSTANCES);
        _Alignas(16) uint32_t table[(WF_RAYS_TABLE_ENTRIES + 16) / 4] = {0};
        const uint64_t balls_ = (uintptr_t)m_balls;
        memcpy(table, &balls_, 8);
        for (uint32_t i = 0; i < 3; i++) table[WF_RAYS_TABLE_ENTRIES / 4 + i] = 1 + i; /* as test_rays.sh links them */
        const struct m_settings w = {rnd(3) ? 0 : 1u << rnd(3), rnd(3) ? 0 : 1 + rnd(2), rnd(3) ? ~0u : rnd(4096), !rnd(4)};
        int wrong = 0;
        for (uint32_t i = 0; i < M_RAYS; i++) {
            struct m_ray r = {.tmin = rnd(4) ? 0 : f(0, 6), .tmax = rnd(4) ? 1000 : f(3, 15)};
            float time[1] = {f(-.1, 1.1)};
            for (int k = 0; k < 3; k++) r.o[k] = f(-9, 9), r.d[k] = (f(-5, 5) - r.o[k]) / 10;
            struct m_hit h = {0}, want = m_search(&r, *time, &w, shapes_);
            if (moves) moving(top, &r, &h, &w, table, time, 0);
            else curves(top, &r, &h, &w, table, 0);
            kinds[want.type]++;
            const float off = 1e-3f * (1 + want.t);
            const int same = w.any ? !h.type == !want.type
                                   : h.type == want.type && (!want.type || fabsf(h.t - want.t) < off) &&
                                         (!want.type || (h.primitive == want.primitive && (h.geometry == want.geometry || h.type == 2) && h.instance == want.instance && h.user == want.user)) &&
                                         (want.type != 3 || fabsf(h.curve - want.curve) < .02f) &&
                                         (want.type != 1 || (fabsf(h.bary[0] - want.bary[0]) < .02f && fabsf(h.bary[1] - want.bary[1]) < .02f));
            if (!same && wrong++ < 3)
                printf("   ray %u: %u at %g, %u/%u/%u, curve %g; should be %u at %g, %u/%u/%u, curve %g\n", i, h.type, h.t, h.instance, h.geometry, h.primitive, h.curve,
                       want.type, want.t, want.instance, want.geometry, want.primitive, want.curve);
        }
        /* two geometries can have the same balls. A ray that only just touches something may be told otherwise after another way of rounding */
        if (wrong > M_RAYS / 300) failed++, printf("%s, round %d: %d of %d rays wrong (cull %u, forced %u, mask %x, any %u)\n", moves ? "moving" : "curves", round, wrong, M_RAYS, w.geometry_cull, w.opacity, w.mask, w.any);
    }
    printf("curves and motion: %llu rays met nothing, %llu triangles, %llu balls, %llu curves: %s\n", (unsigned long long)kinds[0], (unsigned long long)kinds[1],
           (unsigned long long)kinds[2], (unsigned long long)kinds[3], failed ? "FAIL" : "PASS");
    return failed;
}
