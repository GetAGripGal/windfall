// SPDX-License-Identifier: MIT
// `windfall-nvidia desktop`: the Mac's second display on an Nvidia card's monitor (mac_screen.hpp, amdgpu/desktop_mac.mm).
// Frames go through host memory, and the card's copy engine fetches them, on a channel of this program's own.
#include "desktop_mac.hpp"
#include "direct_frames.hpp"
#include "mac_buffers.hpp"
#include "mac_screen.hpp"
#include "malum_iokit.h"
#include "rm_abi.hpp"
#include "windfall_nvidia.h"
#include "windfall_service.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mach/mach_time.h>
#include <vector>

namespace windfall::nvidia {
namespace {

constexpr uint32_t kCommandBytes = 64 << 10;
struct Desktop {
    MacScreen *screen = nullptr;
    io_connect_t connection = 0;
    volatile uint32_t *pointer = nullptr; // its picture, in VRAM
    uint8_t *host = nullptr; // commands, and one frame's worth of rows behind them
    uint64_t hostAddress = 0, vramAddress = 0, room = 0;
    uint32_t copyClass = rm::kAmpereCopy;
    MacBuffers buffers;
    double gpuMs = 0;
    uint64_t submits = 0;
} g;

uint64_t now_us() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return uint64_t(t.tv_sec) * 1000000 + uint64_t(t.tv_nsec) / 1000;
}
void clean(const void *p, uint64_t bytes) {
    const uintptr_t end = uintptr_t(p) + bytes;
    for (uintptr_t a = uintptr_t(p) & ~uintptr_t(63); a < end; a += 64) __asm__ volatile("dc civac, %0" ::"r"(a) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}

bool map(uint32_t type, uint64_t want, mach_vm_address_t &address) {
    mach_vm_size_t size = 0;
    address = 0;
    return IOConnectMapMemory64(g.connection, type, mach_task_self(), &address, &size, kIOMapAnywhere) == KERN_SUCCESS && size >= want;
}

// Host memory for the copy engine. False: the CPU copies
bool open_copies(uint64_t caps) {
    if (!(caps & WF_CAP_CHANNELS) || !(caps & WF_CAP_COHERENT)) return false;
    uint64_t window[2] = {}, at = 0;
    uint32_t n = 2;
    if (IOConnectCallScalarMethod(g.connection, WF_SEL_HOST, nullptr, 0, window, &n) != KERN_SUCCESS || !window[1]) return false;
    g.room = uint64_t(g.screen->pitch) * g.screen->height;
    const uint64_t in[2] = {kCommandBytes + g.room, WF_ALLOC_HOST};
    n = 1;
    if (IOConnectCallScalarMethod(g.connection, WF_SEL_ALLOC, in, 2, &at, &n) != KERN_SUCCESS) return false;
    at -= WF_HOST_OFFSET;
    mach_vm_address_t address;
    if (!map(WF_MAP_HOST_WINDOW | WF_MAP_CACHED, at + in[0], address)) return false;
    g.host = reinterpret_cast<uint8_t *>(address) + at;
    g.hostAddress = window[0] + at;
    return true;
}

// Puts the picture that waits in its buffer on the monitor, if that has taken the one before. True: it still waits
bool present(void *) {
    MacScreen &s = *g.screen;
    if (const uint32_t slot = g.buffers.show(MacScreen::get(s.wanted), MacScreen::get(s.taken))) MacScreen::put(s.wanted, slot);
    return g.buffers.queued();
}
int failed() {
    g.buffers.forget();
    MacScreen::put(g.screen->wanted, MacScreen::kBlack);
    return 0;
}

int copy_rects(void *, const uint8_t *base, size_t stride, const uint32_t (*rects)[4], unsigned count) {
    MacScreen &s = *g.screen;
    const uint64_t begin = now_us();
    uint32_t slot;
    while (!(slot = g.buffers.next(MacScreen::get(s.wanted), MacScreen::get(s.taken)))) {
        if (now_us() - begin > 100000) { // the monitor takes nothing: rather a torn picture than none
            slot = MacScreen::get(s.wanted) == MacBuffers::kFirst ? MacBuffers::kFirst + 1 : MacBuffers::kFirst;
            break;
        }
        usleep(200);
    }
    MacBuffers::Rects all = g.buffers.lacks(slot, rects, count);
    uint64_t bytes = 0;
    for (uint32_t i = 0; i < all.count; i++) bytes += (uint64_t(all.at[i][2]) * 4 + 63) / 64 * 64 * all.at[i][3];
    if (all.whole || bytes > g.room) {
        const uint32_t whole[4] = {0, 0, s.width, s.height};
        memcpy(all.at[0], whole, sizeof whole), all.count = 1;
    }
    auto *commands = reinterpret_cast<uint32_t *>(g.host);
    uint32_t dwords = copy_begin(commands, g.copyClass);
    const uint64_t to = g.vramAddress + s.vram + (slot - 1) * s.step;
    uint64_t used = kCommandBytes;
    for (uint32_t i = 0; i < all.count; i++) {
        const auto [x, y, w, h] = all.at[i];
        const uint32_t pitch = (w * 4 + 63) / 64 * 64;
        for (uint32_t row = 0; row < h; row++) memcpy(g.host + used + uint64_t(row) * pitch, base + size_t(y + row) * stride + size_t(x) * 4, size_t(w) * 4);
        dwords += copy_rows(commands + dwords, g.hostAddress + used, pitch, to + uint64_t(y) * s.pitch + x * 4, s.pitch, w * 4, h);
        used += uint64_t(pitch) * h;
    }
    clean(g.host, dwords * 4);
    clean(g.host + kCommandBytes, used - kCommandBytes);
    const uint64_t entry = wf_nv_entry(g.hostAddress, dwords), zero = 0, start = now_us();
    uint64_t seq = 0, done = 0;
    uint32_t outs = 1;
    if (IOConnectCallMethod(g.connection, WF_SEL_PUSH, &zero, 1, &entry, sizeof entry, &seq, &outs, nullptr, nullptr) != KERN_SUCCESS) return failed();
    const uint64_t wait[2] = {seq, 1000000};
    outs = 1;
    if (IOConnectCallScalarMethod(g.connection, WF_SEL_WAIT, wait, 2, &done, &outs) != KERN_SUCCESS) return failed();
    const uint64_t took = now_us() - start;
    g.gpuMs += double(took) / 1e3, g.submits++;
    __atomic_fetch_add(&s.busy, took, __ATOMIC_RELEASE);
    __atomic_fetch_add(&s.copies, 1, __ATOMIC_RELEASE);
    g.buffers.copied(slot, rects, count);
    present(nullptr);
    return 1;
}

} // namespace

int run_desktop(double fps, double seconds, bool left, bool cpuCopy, bool only) {
    g.screen = MacScreen::open(false);
    MacScreen *s = g.screen;
    if (!s || s->magic != MacScreen::kMagic || s->version != MacScreen::kVersion || !MacScreen::runs(s->server))
        return fprintf(stderr, "No monitor on the card: start it with 'windfall-mac start --monitor any'\n"), 1;
    if (MacScreen::runs(s->client)) return fprintf(stderr, "Another desktop is on the card's monitor (process %d)\n", s->client), 1;
    const io_service_t service = wf_find_accelerator();
    if (!service || IOServiceOpen(service, mach_task_self(), 0, &g.connection) != KERN_SUCCESS) return fprintf(stderr, "Could not open the card's driver\n"), 1;
    IOObjectRelease(service);
    uint64_t info[9] = {};
    uint32_t n = 9;
    mach_vm_address_t vram = 0;
    if (IOConnectCallScalarMethod(g.connection, WF_SEL_INFO, nullptr, 0, info, &n) != KERN_SUCCESS || !(info[8] & WF_CAP_NVIDIA)) return fprintf(stderr, "The card isn't running\n"), 1;
    const uint64_t end = s->vram + s->step * s->buffers, glyph = WF_GLYPH_SIDE * WF_GLYPH_SIDE * 4;
    if (end + glyph > info[1] || !map(WF_MAP_VRAM, end + glyph, vram)) return fprintf(stderr, "The CPU doesn't reach the monitor's memory\n"), 1;
    g.vramAddress = info[3];
    if (info[8] & WF_CAP_NVIDIA_BLACKWELL) g.copyClass = rm::kBlackwellCopy;
    g.pointer = reinterpret_cast<volatile uint32_t *>(vram + end);
    g.buffers = MacBuffers(s->buffers);
    s->wanted = MacScreen::kBlack, s->pointer = 0;
    __atomic_store_n(&s->client, int32_t(getpid()), __ATOMIC_RELEASE);

    windfall_desktop::Target t{};
    t.fb = reinterpret_cast<volatile uint32_t *>(vram + s->vram); // the black one, which the CPU's copies go to
    t.width = s->width, t.height = s->height, t.pitch = s->pitch / 4;
    t.flush = [](void *) { __asm__ volatile("dsb sy" ::: "memory"); };
    if (!cpuCopy && open_copies(info[8])) {
        t.copy_rects = copy_rects;
        t.ready = [](void *) { return g.buffers.next(MacScreen::get(g.screen->wanted), MacScreen::get(g.screen->taken)) != 0; };
        t.present = present;
        t.gpu_stats = [](void *, double *ms, uint64_t *submits) { *ms = g.gpuMs, *submits = g.submits; };
    } else {
        printf("The CPU copies the frames\n");
    }
    t.home = [](void *) { g.buffers.forget(), MacScreen::put(g.screen->wanted, MacScreen::kBlack); };
    t.direct = [](void *, bool alone, uint64_t *shown, bool *waiting) { // twenty times a second, or every millisecond while a program's own frames are shown
        if (!MacScreen::runs(g.screen->server)) {
            fprintf(stderr, "\nThe card was stopped\n");
            _exit(1); // its memory is gone, so nothing is left to clean up there
        }
        static windfall_desktop::DirectFrames direct;
        static windfall_desktop::DirectScreen screen;
        MacScreen &s = *g.screen;
        if (!screen.width)
            screen = {s.width, s.height, s.pitch, RV_RXD_LENT((s.vram + s.step) >> 20, s.step >> 20, s.buffers - 1),
                      [&s] { return MacScreen::get(s.taken) == MacScreen::get(s.wanted); },
                      [&s](uint32_t index, uint64_t) { g.buffers.forget(), MacScreen::put(s.wanted, 2 + index); }, [&s] { g.buffers.forget(), MacScreen::put(s.wanted, MacScreen::kBlack); }};
        const bool on = direct.step(screen, mach_absolute_time(), alone);
        *shown = direct.shown, *waiting = direct.waiting;
        return on;
    };
    static_assert(windfall_desktop::Target::kPointerSide == WF_GLYPH_SIDE);
    t.pointer = [](void *, bool on, int32_t x, int32_t y, const uint32_t *image) {
        for (uint32_t i = 0; image && i < WF_GLYPH_SIDE * WF_GLYPH_SIDE; i++) g.pointer[i] = image[i];
        __asm__ volatile("dsb sy" ::: "memory");
        __atomic_store_n(&g.screen->pointer, on ? MacScreen::pointer_at(x, y) : 0, __ATOMIC_RELEASE);
    };
    static char name[sizeof s->name + 1];
    memcpy(name, s->name, sizeof s->name);
    t.name = *name ? name : "Windfall";
    t.vendor = 0x10de, t.product = s->product;
    if (s->serial) t.serial = s->serial;
    t.seconds = seconds, t.only = only;
    t.hz = std::max(60u, (s->millihertz + 500) / 1000); // a slower monitor leaves pictures out
    return windfall_desktop::run(t, fps, left);
}

} // namespace windfall::nvidia
