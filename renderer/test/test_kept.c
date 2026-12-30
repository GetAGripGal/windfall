/*
 * SPDX-License-Identifier: MIT
 * Textures that the renderer keeps (metal/malum_kept.h): an ID has one owner, equal pictures only, and there is an end to them.
 *   cc -O2 -Wall -Wextra -Irenderer/metal renderer/test/test_kept.c -o /tmp/kept && /tmp/kept
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "malum_kept.h"

static int fails;
#define CHECK(c) ((c) ? (void)0 : (void)(printf("line %d: %s\n", __LINE__, #c), fails++))

static struct kept k;
static struct kept_key key(uint32_t n, uint32_t len) { return (struct kept_key){{n, ~(uint64_t)n}, 64, 64, 80, 256, 0, len}; }

int main(void) {
    /* one bit anywhere changes both hashes, and so does the length */
    enum { N = 4096 };
    uint8_t *p = calloc(1, N + 64);
    for (int round = 0; round < 2; round++) {
        for (size_t n = 1; n < N; n += 211) {
            uint64_t was[2], now[2];
            kept_hash(p, n, was);
            for (size_t i = 0; i < n * 8; i += 3) {
                p[i / 8] ^= 1 << i % 8;
                kept_hash(p, n, now);
                fails += now[0] == was[0] || now[1] == was[1];
                if (i / 8 + 256 < n) {
                    p[i / 8 + 256] ^= 1 << i % 8;
                    kept_hash(p, n, now);
                    fails += now[0] == was[0] || now[1] == was[1];
                    p[i / 8 + 256] ^= 1 << i % 8;
                }
                p[i / 8] ^= 1 << i % 8;
            }
            kept_hash(p, n, now);
            fails += now[0] != was[0] || now[1] != was[1];
            kept_hash(p, n + 1, now);
            fails += now[0] == was[0] || now[1] == was[1];
        }
        for (size_t i = 0; i < N; i++) p[i] = (uint8_t)rand();
    }

    struct kept_key a = key(1, 1000), b = key(2, 1000);
    const uint64_t one = kept_new_id(&k), two = kept_new_id(&k);
    CHECK(one != two && !(one & 31) && !(two & 31) && one >> 62 == 1);
    CHECK(!kept_take(&k, &a) && !kept_drop(&k, 1000));
    CHECK(kept_put(&k, &a, one) && !kept_take(&k, &b));
    struct kept_key c = a;
    c.sw = 5, CHECK(!kept_take(&k, &c));
    c = a, c.w = 63, CHECK(!kept_take(&k, &c));
    c = a, c.hash[1]++, CHECK(!kept_take(&k, &c));
    CHECK(kept_take(&k, &a) == one && !kept_take(&k, &a) && !k.bytes && !k.n); /* once */
    CHECK(kept_put(&k, &a, one) && kept_put(&k, &a, two)); /* two textures had the same picture */
    CHECK(kept_take(&k, &a) + kept_take(&k, &a) == one + two && !kept_take(&k, &a));

    /* unused ones go */
    CHECK(kept_put(&k, &a, one));
    k.now += KEPT_FRAMES, CHECK(!kept_drop(&k, 0));
    CHECK(kept_put(&k, &b, two));
    k.now++, CHECK(kept_drop(&k, 0) == one && !kept_drop(&k, 0) && kept_take(&k, &b) == two);
    /* the oldest go when there are too many, or too many bytes; also when the count of presents starts again at 0 */
    k.now = ~0u - 100;
    for (uint32_t i = 0; i < KEPT_MAX; i++, k.now += i % 4 == 0) {
        c = key(10 + i, 4096);
        CHECK(!kept_drop(&k, c.len) && kept_put(&k, &c, 32 * (i + 1)));
    }
    c = key(9, 4096), CHECK(!kept_put(&k, &c, one));
    CHECK(kept_drop(&k, c.len) == 32 && !kept_drop(&k, c.len) && kept_put(&k, &c, one));
    kept_forget(&k), CHECK(!k.n && !k.bytes && !kept_take(&k, &c));
    c = key(1, KEPT_BYTES / 4);
    for (uint32_t i = 0; i < 4; i++, k.now++) c.hash[0] = i, CHECK(!kept_drop(&k, c.len) && kept_put(&k, &c, 32 * (i + 1)));
    c.hash[0] = 9, CHECK(kept_drop(&k, c.len) == 32 && !kept_drop(&k, c.len) && k.bytes == 3ull * c.len);
    c.len = KEPT_BYTES + 1, CHECK(!kept_put(&k, &c, one));
    kept_forget(&k);

    /* random work: no ID is ever in two places */
    uint64_t own[64] = {0}, out[1024];
    uint32_t what[64], outs = 0;
    for (int i = 0; i < 200000; i++) {
        const int s = rand() % 64;
        const uint32_t v = (uint32_t)rand() % 100;
        if (own[s]) {
            c = key(what[s], 100000 + what[s] * 10000);
            for (uint64_t id; (id = kept_drop(&k, c.len));) if (outs < 1024) out[outs++] = id;
            if (!kept_put(&k, &c, own[s])) fails++;
            own[s] = 0;
        } else {
            c = key(v, 100000 + v * 10000), what[s] = v;
            own[s] = kept_take(&k, &c);
            if (!own[s]) own[s] = kept_new_id(&k);
            for (int j = 0; j < 64; j++) fails += j != s && own[j] == own[s];
            for (uint32_t j = 0; j < outs; j++) fails += out[j] == own[s];
        }
        if (rand() % 50 == 0) k.now++;
        fails += k.bytes > KEPT_BYTES || k.n > KEPT_MAX;
    }

    enum { M = 2016 * 64 * 4 };
    uint8_t *big = calloc(1, M);
    struct timespec t0, t1, t2;
    uint64_t sum[2], all = 0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (int i = 0; i < 500; i++) big[i] ^= 1, kept_hash(big, M, sum), all += sum[0] + sum[1];
    clock_gettime(CLOCK_MONOTONIC, &t1);
    for (int i = 0; i < 500; i++) big[i] ^= 1, all += malum_texel_hash(big, M);
    clock_gettime(CLOCK_MONOTONIC, &t2);
#define MS(a, b) ((double)((b).tv_sec - (a).tv_sec) * 1e3 + (double)((b).tv_nsec - (a).tv_nsec) / 1e6)
    printf("0.5 MB in %.3f ms, malum_texel_hash %.3f ms (%d)\n", MS(t0, t1) / 500, MS(t1, t2) / 500, (int)(all & 1));
    printf("%s: %d faults\n", fails ? "FAIL" : "PASS", fails);
    return fails != 0;
}
