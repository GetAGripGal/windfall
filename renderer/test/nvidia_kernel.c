// SPDX-License-Identifier: MIT
// Stands in for macOS's IOKit and Windfall's kernel module on Linux, so that NVK over radeonsi/nvkmd_windfall.c runs there
// (LD_PRELOAD). One client, one channel. With WINDFALL_NVIDIA_CARD=FILE, which `windfall-nvidia serve` writes on Linux, the
// commands go to the real card. Otherwise there is none: this checks that every command is whole and that the addresses it
// knows are in memory, follows semaphores and linear copies, and runs no shaders and draws nothing.
// At exit it prints "NVIDIA KERNEL: PASS" or "FAIL" with what it saw.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "windfall_abi.h"
#include "windfall_blocks.h"
#include "windfall_nvidia.h"

// Device memory: unaligned accesses need help on Arm, as on macOS
#ifdef __aarch64__
#include "../../radeonsi/vram_fixup.c"
#else
void vram_fixup_install(void *base, uint64_t size) { (void)base, (void)size; }
#endif

#define VRAM_BASE (1ull << 37)
#define IO_BAD 0xe00002c2 // kIOReturnBadArgument
#define IO_NO_MEMORY 0xe00002bd
#define IO_BUSY 0xe00002d5
#define IO_TIMEOUT 0xe00002d6

unsigned mach_task_self_;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct wf_block blocks[WF_MAX_BLOCKS];
static uint32_t nblocks, seq, problems, pushes, entries, copies, launches, draws;
static uint64_t vram_bytes = 12272ull << 20, client_offset = 64ull << 20, client_bytes, host_address = 0xb4c00000, host_bytes = 256ull << 20;
static uint8_t *vram, *host, *visible; // visible: another view of the VRAM that the CPU reaches
static uint64_t visible_bytes;

// --- the real card
static bool real;
static bool blackwell; // without a card: WINDFALL_NVIDIA_TEST=blackwell
static volatile uint8_t *regs;
static uint64_t handoff[14], put, host_first, host_mine;
static char card_file[200];
static uint32_t put_after[WF_NV_RING_ENTRIES]; // where the ring ended behind each sequence number

static void bad(const char *what, uint64_t v) {
    if (problems++ < 40) fprintf(stderr, "NVIDIA KERNEL: %s (0x%" PRIx64 ")\n", what, v);
}

// FILE is what serve() in nvidia/windfall_nvidia.cpp writes. Each program takes a channel that no other has, and that part of
// the card's memory; what a program before it left there doesn't matter.
static bool open_card(void) {
    const char *file = getenv("WINDFALL_NVIDIA_CARD");
    if (!file) {
        const char *kind = getenv("WINDFALL_NVIDIA_TEST");
        blackwell = kind && !strcmp(kind, "blackwell");
        if (blackwell) vram_bytes = 97264ull << 20;
        const char *reach = getenv("WINDFALL_NVIDIA_REACH"); // MiB: 256 is a card in a dock
        visible_bytes = reach ? strtoull(reach, NULL, 0) << 20 : vram_bytes;
        const int fd = memfd_create("vram", MFD_CLOEXEC);
        if (fd < 0 || ftruncate(fd, (off_t)vram_bytes)) return false;
        vram = mmap(NULL, vram_bytes, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_NORESERVE, fd, 0);
        visible = mmap(NULL, visible_bytes, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_NORESERVE, fd, 0);
        host = mmap(NULL, host_bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        client_bytes = visible_bytes - client_offset - (16ull << 20);
        return vram != MAP_FAILED && visible != MAP_FAILED && host != MAP_FAILED;
    }
    char dir[200], hostfile[200], path[256];
    FILE *f = fopen(file, "r");
    unsigned channels = 0, mine = 0;
    bool ok = f && fscanf(f, "pci %199s host %" SCNx64 " %" SCNx64 " hostfile %199s channels %u", dir, &host_address, &host_bytes, hostfile, &channels) == 5 && channels;
    for (;; mine++) {
        for (int i = 0; ok && i < 14; i++) ok = fscanf(f, "%" SCNx64, &handoff[i]) == 1;
        if (!ok) break;
        struct flock l = {.l_type = F_WRLCK, .l_whence = SEEK_SET, .l_start = mine, .l_len = 1};
        snprintf(path, sizeof path, "%s.lock", file);
        const int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600); // stays open: the lock ends with the program
        if (fd >= 0 && !fcntl(fd, F_OFD_SETLK, &l)) break;
        if (fd >= 0) close(fd);
        if (mine + 1 == channels) ok = false;
    }
    if (f) fclose(f);
    if (!ok || (handoff[8] != WF_NV_CARD && handoff[8] != WF_NV_CARD_BLACKWELL) || !handoff[1]) return fprintf(stderr, "NVIDIA KERNEL: %s is not a card's\n", file), false;
    blackwell = handoff[8] == WF_NV_CARD_BLACKWELL;
    vram_bytes = handoff[6] + handoff[7];
    client_bytes = handoff[7] / channels & ~0xffffffull, client_offset = handoff[6] + mine * client_bytes;
    snprintf(path, sizeof path, "%s/resource0", dir);
    const int r = open(path, O_RDWR | O_SYNC | O_CLOEXEC);
    snprintf(path, sizeof path, "%s/resource1", dir);
    const int v = open(path, O_RDWR | O_SYNC | O_CLOEXEC); // not write-combined: test/vram_store.c
    const int h = open(hostfile, O_RDWR | O_CLOEXEC);
    regs = mmap(NULL, 16 << 20, PROT_READ | PROT_WRITE, MAP_SHARED, r, 0);
    vram = mmap(NULL, vram_bytes, PROT_READ | PROT_WRITE, MAP_SHARED, v, 0);
    host = mmap(NULL, host_bytes, PROT_READ | PROT_WRITE, MAP_SHARED, h, 0);
    host_first = host_bytes / channels * mine, host_mine = host_bytes / channels & ~0xffffull;
    visible = vram, visible_bytes = vram_bytes;
    if (regs == MAP_FAILED || vram == MAP_FAILED || host == MAP_FAILED) return perror("NVIDIA KERNEL: can't map the card"), false;
    snprintf(card_file, sizeof card_file, "%s", file);
    put = *(volatile uint32_t *)(vram + handoff[9] + WF_NV_GP_PUT) % WF_NV_RING_ENTRIES;
    for (int quiet = 0; quiet < 20; usleep(10000)) { // a program that was killed may have work on the card
        const uint32_t now = *(volatile uint32_t *)(vram + handoff[3] + 64);
        quiet = now == seq ? quiet + 1 : 0;
        seq = now;
    }
    put_after[seq % WF_NV_RING_ENTRIES] = (uint32_t)put;
    fprintf(stderr, "NVIDIA KERNEL: channel %u, %" PRIu64 " MiB of VRAM\n", mine, client_bytes >> 20);
    return real = true;
}
static void barrier(void) {
#ifdef __aarch64__
    __asm__ volatile("dsb sy" ::: "memory");
#else
    __sync_synchronize();
#endif
}
static volatile uint32_t *vram32(uint64_t at) { return (volatile uint32_t *)(vram + at); }
static uint32_t card_done(void) { return *vram32(handoff[3] + 64); }
static int card_push(const uint64_t *e, uint32_t count) {
    // Room for these entries and the fence: the ring's start is where the last finished one ended.
    const uint32_t done = card_done(), used = (uint32_t)(put - put_after[done % WF_NV_RING_ENTRIES]) % WF_NV_RING_ENTRIES;
    if (seq - done >= WF_NV_RING_ENTRIES - 1 || used + count + 2 > WF_NV_RING_ENTRIES) return IO_BUSY;
    const uint64_t ring = handoff[0];
    for (uint32_t i = 0; i <= count; i++) {
        uint64_t v = i < count ? e[i] : 0;
        if (i == count) {
            const uint64_t slot = ring + WF_NV_PUSH + (seq + 1) % WF_NV_RING_ENTRIES * WF_NV_PUSH_SLOT;
            uint32_t fence[WF_NV_FENCE_DWORDS];
            wf_nv_fence(fence, handoff[5] + handoff[3] + 64, seq + 1);
            for (uint32_t j = 0; j < WF_NV_FENCE_DWORDS; j++) vram32(slot)[j] = fence[j];
            v = wf_nv_entry(handoff[5] + slot, WF_NV_FENCE_DWORDS);
        }
        vram32(ring + put * 8)[0] = (uint32_t)v, vram32(ring + put * 8)[1] = (uint32_t)(v >> 32);
        put = (put + 1) % WF_NV_RING_ENTRIES;
    }
    seq++;
    put_after[seq % WF_NV_RING_ENTRIES] = (uint32_t)put;
    barrier();
    (void)*vram32(ring);
    *vram32(handoff[9] + WF_NV_GP_PUT) = (uint32_t)put;
    barrier();
    (void)*vram32(handoff[9] + WF_NV_GP_PUT);
    *(volatile uint32_t *)(regs + WF_NV_DOORBELL) = (uint32_t)handoff[10];
    return 0;
}

// --- without one
static void *at(uint64_t address, uint64_t bytes, const char *what) {
    if (address >= host_address && address + bytes <= host_address + host_bytes) return host + (address - host_address);
    const uint64_t kind = (address - VRAM_BASE) / WF_NV_TILED, offset = (address - VRAM_BASE) % WF_NV_TILED;
    if (address >= VRAM_BASE && kind < WF_NV_KINDS && offset >= client_offset && offset + bytes <= vram_bytes) return vram + offset;
    bad(what, address);
    return NULL;
}
static uint32_t method[8][0x4000]; // by subchannel
static uint64_t pair(uint32_t s, uint32_t m) { return (uint64_t)method[s][m / 4] << 32 | method[s][m / 4 + 1]; }
static void copy(uint32_t s, uint32_t how) { // LAUNCH_DMA of clc7b5.h
    copies++;
    const uint32_t length = method[s][0x418 / 4], lines = how & 1u << 9 ? method[s][0x41c / 4] : 1;
    const uint64_t from = pair(s, 0x400), to = pair(s, 0x408);
    const uint32_t remap = how & 1u << 10 ? (method[s][0x708 / 4] >> 16 & 3) + 1 : 1, parts = how & 1u << 10 ? (method[s][0x708 / 4] >> 24 & 3) + 1 : 1;
    const uint64_t bytes = (uint64_t)length * remap * parts;
    if ((how & 3) == 0) return; // only a semaphore
    if (!(how >> 7 & 1) || !(how >> 8 & 1)) { // tiled: only where it starts
        if (!(how & 1u << 10)) (void)at(from, 1, "a tiled copy from nowhere");
        (void)at(to, 1, "a tiled copy to nowhere");
        return;
    }
    const bool constant = how & 1u << 10 && (method[s][0x708 / 4] & 7) >= 4;
    for (uint32_t i = 0; i < lines; i++) {
        uint8_t *d = at(to + (uint64_t)i * method[s][0x414 / 4], bytes, "a copy to nowhere");
        const uint8_t *f = constant ? NULL : at(from + (uint64_t)i * method[s][0x410 / 4], bytes, "a copy from nowhere");
        if (d && f) memmove(d, f, bytes);
        else if (d && remap == 4) for (uint64_t j = 0; j < bytes; j += 4) memcpy(d + j, &method[s][0x700 / 4], 4);
        else if (!d || !constant) return;
    }
}
static void run_method(uint32_t s, uint32_t m, uint32_t v) {
    method[s][m / 4] = v;
    if (m < 0x100) return;
    if (s == 4 && m == 0x300) copy(s, v);
    if (s == 1 && m == 0x2b4) launches++, (void)at((uint64_t)v << 8, 256, "a launch from nowhere");
    if (s == 0 && (m == 0x1b0c || m == 0x1614)) { // SET_REPORT_SEMAPHORE_D
        const uint32_t payload = method[0][0x1b08 / 4];
        uint8_t *p = m == 0x1b0c ? at(pair(0, 0x1b00), 4, "a report to nowhere") : NULL;
        if (p && !(v & 3)) memcpy(p, &payload, 4);
    }
    if (s == 0 && (m == 0x1510 || m == 0x1614 || m == 0x1618)) {
        draws++;
        for (uint32_t i = 0; i < 8; i++) // SET_COLOR_TARGET_FORMAT and _A of clc797.h
            if (method[0][(0x810 + i * 64) / 4]) (void)at(pair(0, 0x800 + i * 64), 1, "a draw to nowhere");
    }
}
static void run_push(const uint64_t *e, uint32_t count) {
    static struct { uint32_t type, s, m, left; } h; // a method may go on in the next entry
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t words = (uint32_t)(e[i] >> 42) & 0x1fffff;
        const uint32_t *p = at(e[i] & 0xffffffffffull, words * 4ull, "commands from nowhere");
        if (e[i] & 3) bad("an entry with flags", e[i]);
        for (uint32_t j = 0; p && j < words; j++) {
            const uint32_t v = p[j];
            if (h.left) {
                run_method(h.s, h.m, v);
                h.left--;
                if (h.type == 1 || h.type == 5) h.m += 4;
                if (h.type == 5) h.type = 3;
                continue;
            }
            h.type = v >> 29, h.s = v >> 13 & 7, h.m = (v & 0x1fff) << 2, h.left = v >> 16 & 0x1fff;
            if (h.type == 4) run_method(h.s, h.m, h.left), h.left = 0;
            else if (h.type != 1 && h.type != 3 && h.type != 5) {
                if (v) bad("not a method", v);
                h.left = 0;
            }
        }
    }
    if (h.left) bad("a submission ends inside a method", h.m), h.left = 0;
    seq++;
}

// --- IOKit
void *IOServiceMatching(const char *name) { return (void *)(uintptr_t)name; }
void *IOServiceNameMatching(const char *name) { return (void *)(uintptr_t)name; }
unsigned IOServiceGetMatchingService(unsigned port, void *matching) { return !port && !strcmp(matching, WF_SERVICE_CLASS); }
int IOObjectRelease(unsigned o) { return (void)o, 0; }
int IOServiceClose(unsigned c) { return (void)c, 0; }
static void report(void) {
    fprintf(stderr, "NVIDIA KERNEL: %s, %u submissions, %u entries, %u copies, %u launches, %u draws, %u problems\n", problems ? "FAIL" : "PASS", pushes,
            entries, copies, launches, draws, problems);
}
static void ended(int s) { // the renderer's tests end it so
    (void)s;
    report();
    _exit(problems != 0);
}
int IOServiceOpen(unsigned s, unsigned task, uint32_t type, unsigned *connect) {
    (void)s, (void)task, (void)type;
    if (!open_card()) return -1;
    atexit(report);
    signal(SIGTERM, ended);
    fprintf(stderr, "NVIDIA KERNEL: %s\n", real ? "a card" : "no card");
    *connect = 1;
    return 0;
}
int IOConnectMapMemory64(unsigned c, uint32_t type, unsigned task, uint64_t *addr, uint64_t *size, uint32_t opt) {
    (void)c, (void)task, (void)opt;
    if (type == (WF_MAP_HOST_WINDOW | WF_MAP_CACHED)) type = WF_MAP_HOST_WINDOW;
    if (type != WF_MAP_VRAM && type != WF_MAP_HOST_WINDOW) return IO_BAD;
    *addr = (uintptr_t)(type == WF_MAP_VRAM ? visible : host), *size = type == WF_MAP_VRAM ? visible_bytes : host_bytes;
    return 0;
}

int IOConnectCallMethod(unsigned c, uint32_t sel, const uint64_t *in, uint32_t nin, const void *data, size_t bytes, uint64_t *out,
                        uint32_t *nout, void *data_out, size_t *bytes_out) {
    static const uint8_t kIn[WF_SEL_COUNT] = {[WF_SEL_WAIT] = 2, [WF_SEL_ALLOC] = 2, [WF_SEL_FREE] = 1, [WF_SEL_PUSH] = 1};
    static const uint8_t kOut[WF_SEL_COUNT] = {[WF_SEL_INFO] = 9, [WF_SEL_WAIT] = 1, [WF_SEL_ALLOC] = 1, [WF_SEL_IDS] = 7, [WF_SEL_HOST] = 2, [WF_SEL_PUSH] = 1};
    (void)c, (void)data_out, (void)bytes_out;
    if (sel >= WF_SEL_COUNT || nin < kIn[sel] || (kOut[sel] && (!nout || *nout < kOut[sel]))) return IO_BAD;
    int r = 0;
    pthread_mutex_lock(&lock);
    switch (sel) {
    case WF_SEL_INFO: {
        const uint64_t v[9] = {0, visible_bytes, vram_bytes >> 20, VRAM_BASE, client_offset, client_bytes, seq, WF_ABI_VERSION,
                               WF_CAP_HOST_WINDOW | (getenv("WINDFALL_NVIDIA_NO_SNOOP") ? 0 : WF_CAP_COHERENT) | WF_CAP_IDS | WF_CAP_NVIDIA |
                                  WF_CAP_CHANNELS | (blackwell ? WF_CAP_NVIDIA_BLACKWELL : 0)};
        memcpy(out, v, sizeof v);
        break;
    }
    case WF_SEL_IDS: memset(out, 0, 56), out[0] = blackwell ? 0x2bb4 : 0x2503, out[1] = 0xa1; break;
    case WF_SEL_HOST: out[0] = host_address, out[1] = host_bytes; break;
    case WF_SEL_ALLOC: {
        const bool h = in[1] & WF_ALLOC_HOST, top = !h && !(in[1] & WF_ALLOC_HIGH) && in[1] & WF_ALLOC_TOP;
        if (!host_mine) host_mine = host_bytes;
        const bool high = !h && in[1] & WF_ALLOC_HIGH;
        const uint64_t lo = high ? visible_bytes : h ? WF_HOST_OFFSET + host_first : client_offset + (top ? wf_reserve(client_bytes) : 0);
        const uint64_t hi = high ? vram_bytes - (16ull << 20) : h ? WF_HOST_OFFSET + host_first + host_mine : client_offset + client_bytes;
        r = in[0] && lo < hi && wf_blocks_alloc(blocks, &nblocks, &lock, (in[0] + 0xffff) & ~0xffffull, lo, hi, top, out) ? 0 : (int)IO_NO_MEMORY;
        static bool said;
        if (high && !r && !said) said = true, fprintf(stderr, "NVIDIA KERNEL: no CPU reaches VRAM +0x%llx\n", (unsigned long long)*out);
        break;
    }
    case WF_SEL_FREE: wf_blocks_free(blocks, &nblocks, &lock, in[0], 0); break;
    case WF_SEL_PUSH: {
        const uint32_t count = (uint32_t)(bytes / 8);
        if (in[0] || !count || count > WF_PUSH_MAX || bytes % 8) {
            r = IO_BAD;
        } else if (real) {
            r = card_push(data, count);
        } else {
            run_push(data, count);
        }
        if (!r) out[0] = seq, pushes++, entries += count;
        break;
    }
    case WF_SEL_WAIT:
        if (real) {
            struct timespec t;
            clock_gettime(CLOCK_MONOTONIC, &t);
            const uint64_t start = (uint64_t)t.tv_sec * 1000000 + (uint64_t)t.tv_nsec / 1000;
            pthread_mutex_unlock(&lock);
            while ((int32_t)(card_done() - (uint32_t)in[0]) < 0 && !r) {
                usleep(20);
                clock_gettime(CLOCK_MONOTONIC, &t);
                if ((uint64_t)t.tv_sec * 1000000 + (uint64_t)t.tv_nsec / 1000 - start >= in[1]) r = (int)IO_TIMEOUT;
                if (r && access(card_file, F_OK)) r = (int)0xe00002d8; // kIOReturnNotReady: serve found an error
            }
            pthread_mutex_lock(&lock);
            if ((int32_t)(card_done() - (uint32_t)in[0]) >= 0) r = 0;
            barrier();
            out[0] = card_done();
        } else {
            out[0] = seq;
            if ((int32_t)(seq - (uint32_t)in[0]) < 0) r = (int)IO_TIMEOUT;
        }
        break;
    default: r = (int)IO_BAD;
    }
    if (nout) *nout = kOut[sel];
    pthread_mutex_unlock(&lock);
    return r;
}
