/* SPDX-License-Identifier: MIT
 * test_direct.cpp's program: malum_direct.h with textures that are one number each. Writing a buffer takes two steps with time
 * between them, so a buffer that is shown meanwhile is seen half written. */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

struct rwa_texture { _Atomic unsigned first, second; };
struct rwa_texture_shape { unsigned pixel_format, type, width, height, depth, array_length, mip_levels, sample_count, usage; };
struct rwa_texture test_buffers[8]; /* by MiB / 16, as the display lends them */
static void *dev;
static struct rwa_texture *rwa_texture_from_surface(void *d, const struct rwa_texture_shape *s, int id, int plane, unsigned pitch, char *why, size_t n) {
    (void)d, (void)s, (void)plane, (void)pitch, (void)why, (void)n;
    return &test_buffers[id / 16 % 8];
}
static void rwa_texture_destroy(struct rwa_texture *t) { (void)t; }
static int rwa_texture_copy(struct rwa_texture *from, int a, int b, const unsigned *o, const unsigned *size, struct rwa_texture *to, int c, int d,
                            const unsigned *p, char *why, size_t n) {
    (void)a, (void)b, (void)o, (void)size, (void)c, (void)d, (void)p, (void)why, (void)n;
    to->first = from->first;
    usleep(300);
    to->second = from->second;
    return 0;
}
static int rwa_finish(void *d, char *why, size_t n) { return (void)d, (void)why, (void)n, 0; }
static double now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}
#include "malum_direct.h"

int test_frame(unsigned number, unsigned w, unsigned h, int stays) {
    struct rwa_texture t = {number, number};
    return direct_texture(&t, w, h, stays);
}
/* The same as malum_appd.c does it: the frame is published on another thread, some time after the copy was sent */
static struct { uint64_t seq; unsigned slot; } sent;
static void *finish(void *arg) {
    (void)arg;
    usleep(400);
    direct_publish(sent.seq, sent.slot, 1);
    return NULL;
}
int test_frame_later(unsigned number, unsigned w, unsigned h) {
    static pthread_t thread;
    static int runs;
    if (runs) pthread_join(thread, NULL), runs = 0;
    struct rwa_texture t = {number, number};
    const int slot = direct_copy(&t, w, h, 0, &sent.seq);
    if (slot < 0) return 0;
    sent.slot = (unsigned)slot;
    runs = !pthread_create(&thread, NULL, finish, NULL);
    if (!runs) finish(NULL);
    return 1;
}
void test_whole(void) { direct_whole(); }
void test_end(void) { direct.file->active = 0; }
