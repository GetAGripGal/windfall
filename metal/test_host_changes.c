// SPDX-License-Identifier: MIT
// host_changes.h has to notice every write to a watched piece. Runs on any Mac, without a card:
//   clang -O2 -Wall -Wextra -Werror metal/test_host_changes.c -o build/test_host_changes && build/test_host_changes
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include "host_changes.h"

enum { PIECES = 24 };
static const uint64_t kPiece = 16ull << 20;
static struct host_watch w[PIECES];
static uint8_t *buf;
static int failed;

static void expect(int ok, const char *what) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    failed += !ok;
}
static int watch(int i) { return host_watch_begin(&w[i], buf + i * kPiece, kPiece); }
static int same(int i) { return host_watch_unchanged(&w[i], buf + i * kPiece, kPiece); }
static int watch_all(void) {
    int ok = 1;
    for (int i = 0; i < PIECES; ++i) ok &= watch(i);
    return ok;
}
static int same_all(void) {
    int ok = 1;
    for (int i = 0; i < PIECES; ++i) ok &= same(i);
    return ok;
}

/* What metal/device.m does with it (piece_changed), with `card` for the card's copy: threads and system calls write while it
 * looks, and once they stand still, one more look has to bring the last byte over. */
enum { WRITERS = 4, ROUNDS = 200, RACED = 4 };
static uint8_t *card;
static uint64_t sums[PIECES];
static unsigned quiet[PIECES], hashed, looked;
static atomic_int writing, stop, finished;
static pthread_mutex_t turn = PTHREAD_MUTEX_INITIALIZER;
static int zeros;

static uint64_t sum_of(const uint8_t *p) {
    uint64_t h = 1, v;
    for (uint64_t i = 0; i < kPiece; i += 8) memcpy(&v, p + i, 8), h = (h ^ v) * 0xff51afd7ed558ccdull, h ^= h >> 32;
    return h;
}
static void look(int i) {
    ++looked;
    if (w[i].copy && same(i)) return;
    host_watch_end(&w[i], kPiece);
    if (quiet[i] >= 2) watch(i);
    ++hashed;
    const uint64_t h = sum_of(buf + i * kPiece);
    if (h == sums[i]) {
        ++quiet[i];
        return;
    }
    host_watch_end(&w[i], kPiece);
    quiet[i] = 0, sums[i] = h;
    memcpy(card + i * kPiece, buf + i * kPiece, kPiece);
}
static void *writer(void *arg) {
    uint32_t r = 77 + (uint32_t)(uintptr_t)arg;
    while (!stop) {
        pthread_mutex_lock(&turn);
        const int on = writing > 0;
        if (on) --writing;
        pthread_mutex_unlock(&turn);
        if (!on) {
            usleep(20);
            continue;
        }
        r = r * 1664525 + 1013904223;
        uint8_t *at = buf + (r >> 8) % ((RACED * kPiece) - 8192);
        if (r >> 28 < 4) (void)!read(zeros, at, 8192);
        else if (r >> 28 == 4) mach_vm_copy(mach_task_self(), (mach_vm_address_t)(buf + (PIECES - 1) * kPiece), vm_page_size,
                                            (mach_vm_address_t)at & ~(uint64_t)vm_page_mask);
        else __atomic_fetch_add(at, 1, __ATOMIC_RELAXED);
        atomic_fetch_add(&finished, 1);
    }
    return NULL;
}
static void race(void) {
    pthread_t t[WRITERS];
    unsigned stale = 0, asked = 0;
    card = calloc(RACED, kPiece), zeros = open("/dev/zero", O_RDONLY);
    if (!card || zeros < 0) exit(1);
    for (int i = 0; i < RACED; ++i) sums[i] = sum_of(card), quiet[i] = 0;
    for (uintptr_t i = 0; i < WRITERS; ++i) pthread_create(&t[i], NULL, writer, (void *)i);
    for (int round = 0; round < ROUNDS; ++round) {
        const int n = round % 5 ? 0 : 1 + round % 7 * 3; /* most rounds stand still, so that pieces get watched */
        asked += (unsigned)n, writing = n;
        for (int i = 0; i < RACED; ++i) look(i);
        while ((unsigned)finished != asked) usleep(20);
        for (int i = 0; i < RACED; ++i) look(i);
        stale += memcmp(card, buf, RACED * kPiece) != 0;
    }
    stop = 1;
    for (int i = 0; i < WRITERS; ++i) pthread_join(t[i], NULL);
    printf("     %u writes, %u looks, %u of them had to read the memory\n", asked, looked, hashed);
    expect(!stale && hashed < looked, "threads, read() and vm_copy while it looks: nothing missed");
    for (int i = 0; i < RACED; ++i) host_watch_end(&w[i], kPiece);
    free(card);
}

int main(void) {
    buf = calloc(PIECES, kPiece);
    if (!buf) return 1;
    expect(watch_all() && same_all(), "memory nobody has touched yet");
    volatile uint8_t sum = 0;
    for (uint64_t i = 0; i < PIECES * kPiece; i += vm_page_size) sum += buf[i];
    expect(same_all(), "reading isn't a write");
    buf[kPiece * 3] = 1;
    expect(!same(3), "one byte in untouched memory");
    memset(buf, 5, PIECES * kPiece);
    int all = 1;
    for (int i = 0; i < PIECES; ++i) all &= !same(i);
    expect(all, "everything written");
    expect(watch_all() && same_all(), "watched again");
    expect(same(PIECES - 1) && (buf[kPiece - 1] ^= 1, !same(0)) && same(PIECES - 1), "the last byte of a piece, far from another");
    const int zero = open("/dev/zero", O_RDONLY);
    expect(watch(1) && watch(2) && read(zero, buf + 2 * kPiece - vm_page_size, 2 * vm_page_size) > 0 && !same(1) && !same(2),
           "read() across two pieces");
    int missed = 0, refused = 0;
    for (int i = 0; i < 2000; ++i) {
        refused += !watch(4);
        buf[4 * kPiece + (uint64_t)i * 8191 % kPiece] ^= 1;
        missed += same(4);
    }
    expect(!missed && !refused, "2000 writes, watched again after each");
    expect(watch(5) && !mlock(buf + 5 * kPiece, kPiece) && !same(5) && !watch(5), "wired memory is refused");
    munlock(buf + 5 * kPiece, kPiece);
    uint8_t *shared = mmap(NULL, kPiece, PROT_READ | PROT_WRITE, MAP_ANON | MAP_SHARED, -1, 0);
    struct host_watch s = {0, 0};
    shared[0] = 1;
    const int took = host_watch_begin(&s, shared, kPiece);
    shared[1] = 1;
    expect(!took || !host_watch_unchanged(&s, shared, kPiece), took ? "shared memory: write seen" : "shared memory is refused");
    host_watch_end(&s, kPiece);
    for (int i = 0; i < PIECES; ++i) host_watch_end(&w[i], kPiece);
    expect(!same(6), "nothing is watched after the end");
    race();
    free(buf);
    return failed != 0;
}
