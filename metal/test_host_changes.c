// SPDX-License-Identifier: MIT
// host_changes.h has to notice every write to a watched piece. Runs on any Mac, without a card:
//   clang -O2 -Wall -Wextra -Werror metal/test_host_changes.c -o build/test_host_changes && build/test_host_changes
#include <fcntl.h>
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
    free(buf);
    return failed != 0;
}
