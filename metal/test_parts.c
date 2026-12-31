// SPDX-License-Identifier: MIT
/* parts.h without a card: pieces never overlap, are aligned, need few blocks, and every block but one goes back.
 * cc -O2 -Wall -Wextra -Werror -Iinclude metal/test_parts.c -o /tmp/parts && /tmp/parts */
#include <stdio.h>
#include <string.h>
#include "parts.h"

enum { kBlocks = 64, kBlock = 1 << 20, kParts = 6000 };
static int taken[kBlocks], now, most, refuse;
static int take(uint64_t size, int prefer_high, uint64_t *offset, int *high) {
    if (refuse || size != kBlock) return 0;
    for (int i = 0; i < kBlocks; ++i) {
        if (taken[i]) continue;
        taken[i] = 1;
        most = ++now > most ? now : most;
        *offset = ((uint64_t)i + 1) * kBlock, *high = prefer_high;
        return 1;
    }
    return 0;
}
static void give(uint64_t offset, uint64_t size) {
    (void)size;
    taken[offset / kBlock - 1] = 0;
    --now;
}
static uint8_t used[(kBlocks + 1) * (uint64_t)kBlock / WF_PART_ALIGN];
static struct { struct wf_part_block *b; uint64_t at, size; } part[kParts];
static int mark(uint64_t at, uint64_t size, int on) {
    for (uint64_t i = at / WF_PART_ALIGN; i < (at + size + WF_PART_ALIGN - 1) / WF_PART_ALIGN; ++i) {
        if (used[i] == on) return 0;
        used[i] = (uint8_t)on;
    }
    return 1;
}
#define CHECK(x) do { if (!(x)) return printf("FAIL line %d: %s\n", __LINE__, #x), 1; } while (0)

int main(void) {
    struct wf_parts p = {.block = kBlock, .prefer_high = 1, .alloc = take, .free = give};
    uint64_t at;
    srand(1);
    for (int round = 0; round < 60000; ++round) {
        const int i = rand() % kParts;
        if (part[i].b) {
            CHECK(mark(part[i].at, part[i].size, 0));
            wf_parts_free(&p, part[i].b, part[i].at);
            part[i].b = NULL;
            continue;
        }
        part[i].size = rand() % 8 ? 1 + (uint64_t)rand() % 700 : 1 + (uint64_t)rand() % 20000;
        part[i].b = wf_parts_alloc(&p, part[i].size, &part[i].at);
        CHECK(part[i].b && part[i].b->high == 1 && part[i].at % WF_PART_ALIGN == 0);
        CHECK(part[i].at >= part[i].b->offset && part[i].at + part[i].size <= part[i].b->offset + part[i].b->size);
        CHECK(mark(part[i].at, part[i].size, 1));
    }
    CHECK(most > 1 && most < 24); /* about 3000 pieces, 9 MB */
    refuse = 1;
    CHECK(!wf_parts_alloc(&p, kBlock, &at) && !wf_parts_alloc(&p, kBlock + 1, &at) && !wf_parts_alloc(&p, 0, &at));
    refuse = 0;
    for (int i = 0; i < kParts; ++i)
        if (part[i].b) wf_parts_free(&p, part[i].b, part[i].at);
    CHECK(now == 1 && p.first && !p.first->next && !p.first->count);
    /* the one that stays is whole again */
    CHECK(wf_parts_alloc(&p, kBlock, &at) == p.first && now == 1);
    printf("parts: ok, at most %d blocks\n", most);
    return 0;
}
