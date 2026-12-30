// SPDX-License-Identifier: MIT
// A second display of a stock Mac on an Nvidia card's monitor. `windfall-nvidia serve --monitor` looks after the monitor, because
// the firmware answers only to it. `windfall-nvidia desktop` has the Mac's frames and puts them into the buffers. They talk
// through this small file, which `serve` makes. Buffer 1 stays black: it is shown while no `desktop` runs.
// `desktop` lends the others to a program that draws the whole monitor itself (include/rx_scanout.h, RV_RXD_LENT).
#pragma once
#include <cerrno>
#include <cstdint>
#include <fcntl.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace windfall::nvidia {

struct MacScreen {
    static constexpr uint32_t kMagic = 0x4d4e4657, kVersion = 4; // "WFNM"
    static constexpr const char *kPath = "/tmp/windfall-nvidia.screen";
    static constexpr uint32_t kBlack = 1; // slots count from 1
    uint32_t magic, version;
    int32_t server, client;            // the two programs' process IDs, 0: none
    uint64_t vram, step;               // where the buffers start in VRAM, and how far they are apart; both in bytes
    uint32_t width, height, pitch, millihertz; // pitch in bytes
    uint32_t serial, product;          // the monitor's, and the card's
    uint32_t buffers;                  // how many there are
    char name[16];                     // the monitor's
    uint64_t pointer;                  // by the client: pointer_at(), or 0: hidden. Its picture is behind the last buffer
    uint32_t wanted;                   // by the client: the slot to show
    uint32_t taken;                    // by the server: the slot that is on the monitor, and no other one is
    uint64_t busy;                     // by the client: how long the card has copied frames, in us
    uint32_t copies;                   // by the client: in how many pieces of work

    static bool runs(int32_t pid) { return pid > 0 && (!kill(pid, 0) || errno == EPERM); }
    static uint32_t get(const uint32_t &v) { return __atomic_load_n(&v, __ATOMIC_ACQUIRE); }
    static void put(uint32_t &v, uint32_t to) { __atomic_store_n(&v, to, __ATOMIC_RELEASE); }
    static uint64_t pointer_at(int32_t x, int32_t y) { return 1ull << 63 | uint64_t(uint16_t(x)) << 16 | uint16_t(y); }
    bool pointer_now(int32_t &x, int32_t &y) const {
        const uint64_t v = __atomic_load_n(&pointer, __ATOMIC_ACQUIRE);
        x = int16_t(v >> 16), y = int16_t(v);
        return v >> 63;
    }
    // What the server shows now. A client that ended without a word leaves black.
    uint32_t slot(uint32_t buffers) const {
        const uint32_t want = get(wanted);
        return want >= 1 && want <= buffers && runs(int32_t(get(reinterpret_cast<const uint32_t &>(client)))) ? want : kBlack;
    }

    // nullptr: it can't be made, or there is none of this user's. make: a new, empty one
    static MacScreen *open(bool make, const char *path = kPath) {
        if (make) unlink(path);
        const int fd = ::open(path, O_RDWR | O_NOFOLLOW | (make ? O_CREAT | O_EXCL : 0), 0600);
        if (fd < 0) return nullptr;
        struct stat st{};
        void *p = MAP_FAILED;
        if ((!make || !ftruncate(fd, sizeof(MacScreen))) && !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_uid == geteuid() && size_t(st.st_size) >= sizeof(MacScreen))
            p = mmap(nullptr, sizeof(MacScreen), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        ::close(fd);
        return p == MAP_FAILED ? nullptr : static_cast<MacScreen *>(p);
    }
};

// The copy engine's commands (clc7b5.h, MIT; the same in Blackwell's 0xcab5): rows of `bytes` each, from and to any address of the shaders'
constexpr uint32_t kCopyDwords = 11;
inline uint32_t copy_rows(uint32_t *p, uint64_t from, uint32_t fromPitch, uint64_t to, uint32_t toPitch, uint32_t bytes, uint32_t rows) {
    constexpr auto method = [](uint32_t at, uint32_t count) { return 1u << 29 | count << 16 | 4u << 13 | at >> 2; }; // subchannel 4
    p[0] = method(0x400, 8); // OFFSET_IN, OFFSET_OUT, PITCH_IN, PITCH_OUT, LINE_LENGTH_IN, LINE_COUNT
    p[1] = uint32_t(from >> 32), p[2] = uint32_t(from);
    p[3] = uint32_t(to >> 32), p[4] = uint32_t(to);
    p[5] = fromPitch, p[6] = toPitch, p[7] = bytes, p[8] = rows;
    p[9] = method(0x300, 1); // LAUNCH_DMA
    p[10] = 2 | 1u << 2 | 1u << 7 | 1u << 8 | 1u << 9; // after what came before, flush, both in rows, many of them
    return kCopyDwords;
}
constexpr uint32_t kCopyBeginDwords = 2;
inline uint32_t copy_begin(uint32_t *p, uint32_t cls) { // cls: the copy engine's class, which must be the card's
    p[0] = 1u << 29 | 1u << 16 | 4u << 13, p[1] = cls; // SET_OBJECT
    return kCopyBeginDwords;
}

// `windfall-nvidia desktop` (desktop.cpp): runs until Ctrl-C
int run_desktop(double fps, double seconds, bool left, bool cpuCopy, bool only);

} // namespace windfall::nvidia
