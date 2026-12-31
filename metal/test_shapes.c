/*
 * SPDX-License-Identifier: MIT
 * compiler/ray_shapes.c on the CPU: random curves and triangles that move, against a slow search in double precision.
 * test_rays.sh runs it. By hand:
 *   clang -std=gnu11 -O2 -Iinclude metal/test_shapes.c -o test_shapes -lm && ./test_shapes [SEED]
 */
#define RAY_SHAPES_HOST
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../compiler/ray_shapes.c"

static double f(double lo, double hi) { return lo + (hi - lo) * rand() / RAND_MAX; }
static double c[4][4]; /* c[power][x, y, z, radius] */
static void curve_at(double u, double p[4], double dp[4], double ddp[4]) {
    for (int k = 0; k < 4; k++)
        p[k] = c[0][k] + u * (c[1][k] + u * (c[2][k] + u * c[3][k])), dp[k] = c[1][k] + u * (2 * c[2][k] + 3 * u * c[3][k]), ddp[k] = 2 * c[2][k] + 6 * u * c[3][k];
}
static double dot3(const double *a, const double *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
/* 0 where the ray (d has length 1) meets it. *t: where; *out: whether from outside */
static double search_at(int is_flat, const double *o, const double *d, double u, double *t, int *out) {
    double p[4], dp[4], ddp[4], v[3];
    curve_at(u, p, dp, ddp);
    for (int k = 0; k < 3; k++) v[k] = p[k] - o[k];
    if (is_flat) {
        *t = dot3(v, d);
        *out = dot3(v, v) - *t * *t <= p[3] * p[3];
        return dot3(v, dp) - *t * dot3(dp, d);
    }
    *t = dot3(v, dp) / dot3(d, dp);
    for (int k = 0; k < 3; k++) v[k] = o[k] + *t * d[k] - p[k];
    double n[3];
    for (int k = 0; k < 3; k++) n[k] = v[k] * (dot3(dp, dp) - dot3(v, ddp)) - dp[k] * p[3] * dp[3];
    *out = dot3(d, n) < 0;
    return dot3(v, v) - p[3] * p[3];
}
static int search(int is_flat, const double *o, const double *d, double *t, double *u) {
    enum { N = 3000 };
    int hit = 0, out;
    double before = search_at(is_flat, o, d, 0, &(double){0}, &out);
    for (int i = 1; i <= N; i++) {
        double lo = (i - 1.0) / N, hi = (double)i / N, x;
        const double now = search_at(is_flat, o, d, hi, &x, &out);
        if (is_flat ? before <= 0 && now > 0 : before * now <= 0) {
            for (int k = 0; k < 40; k++) {
                const double m = (lo + hi) / 2;
                if ((search_at(is_flat, o, d, m, &x, &out) > 0) == (now > 0)) hi = m;
                else lo = m;
            }
            const double far = search_at(is_flat, o, d, hi, &x, &out);
            if (out && fabs(far) < 1e-6 && x > 0 && x < *t) *t = x, *u = hi, hit = 1;
        }
        before = now;
    }
    return hit;
}
int main(int argc, char **argv) {
    srand(argc > 1 ? (unsigned)atoi(argv[1]) : 1);
    int failed = 0;
    for (int kind = 0; kind < 6; kind++) { /* flat or round; thick, thin like hair, straight */
        const int is_flat = kind & 1, thin = kind / 2 == 1, straight = kind / 2 == 2;
        int hits = 0, missed = 0, extra = 0, far = 0;
        for (int n = 0; n < 6000; n++) {
            _Alignas(16) float data[2][4][4];
            struct wf_rays_geometry g = {.flags = WF_RAYS_GEOMETRY_SHAPES | WF_RAYS_GEOMETRY_CURVES | (is_flat ? WF_RAYS_GEOMETRY_FLAT : 0) |
                                                  (straight ? WF_RAYS_GEOMETRY_STRAIGHT : 0)};
            const int keys = 1 + rand() % 2;
            const double part = f(0, 1);
            g.motion = (struct wf_rays_motion){.data = (uintptr_t)data, .keys = (uint32_t)keys, .start = 2, .scale = 4};
            memset(c, 0, sizeof c);
            for (int k = 0; k < keys; k++) {
                double p[4][4]; /* Catmull-Rom's points, a hair's way or anywhere */
                for (int i = 0; i < 4; i++) {
                    for (int a = 0; a < 3; a++) p[i][a] = i && thin ? p[i - 1][a] + f(-.2, .3) : f(-1, 1);
                    p[i][3] = thin ? f(.002, .006) : f(.05, .15);
                }
                for (int a = 0; a < 4; a++) {
                    const double x[4] = {p[0][a], p[1][a], p[2][a], p[3][a]};
                    const double w[4] = {x[1], straight ? x[2] - x[1] : (x[2] - x[0]) / 2, straight ? 0 : x[0] - 2.5 * x[1] + 2 * x[2] - .5 * x[3],
                                         straight ? 0 : (x[3] - x[0]) / 2 + 1.5 * (x[1] - x[2])};
                    for (int i = 0; i < 4; i++) data[k][i][a] = (float)w[i], c[i][a] += data[k][i][a] * (keys == 1 ? 1 : k ? part : 1 - part);
                }
            }
            /* at a place in it or next to it, from anywhere */
            double p[4], dp[4], ddp[4], o[3], d[3], length = 0;
            curve_at(f(0, 1), p, dp, ddp);
            const double away = f(1, 20);
            for (int a = 0; a < 3; a++) d[a] = f(-1, 1), length += d[a] * d[a];
            for (int a = 0; a < 3; a++) d[a] /= sqrt(length), o[a] = p[a] + f(-1, 1) * p[3] - away * d[a];
            const double by = f(.5, 3);
            float ray[6], to[3] = {0};
            for (int a = 0; a < 3; a++) ray[a] = (float)o[a], o[a] = ray[a], ray[3 + a] = (float)(d[a] * by), d[a] = ray[3 + a];
            length = sqrt(dot3(d, d));
            for (int a = 0; a < 3; a++) d[a] /= length;
            double t = 100, u = 0;
            const int right = search(is_flat, o, d, &t, &u);
            const uint32_t got = wf_ray_shape(&g, 0, (float)(2 + part / 4), ray, 0, (float)(100 / length), to);
            hits += right;
            missed += right && !got, extra += got && !right;
            far += right && got && fabs(to[0] * length - t) > .1 * p[3] + 1e-5 * away;
        }
        const int wrong = missed + extra + far;
        printf("%s %s: %d hits, %d missed, %d too many, %d elsewhere\n", is_flat ? "flat" : "round", straight ? "straight" : thin ? "thin" : "thick", hits, missed, extra, far);
        failed |= wrong > hits / 50; /* those that only just touch it */
    }
    printf("%s\n", failed ? "FAIL" : "PASS");
    return failed;
}
