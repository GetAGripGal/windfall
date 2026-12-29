// SPDX-License-Identifier: MIT
// Frames straight on the card's monitor: a program's side (renderer/metal/rwa/malum_direct.h) and the display's
// (amdgpu/direct_frames.hpp) against each other, in two threads, with a monitor of 500 Hz. Usage: test_direct.sh
#include "direct_frames.hpp"
#include <mach/mach_time.h>

#include <atomic>
#include <cstdio>
#include <thread>

extern "C" {
struct Texture { std::atomic<unsigned> first, second; };
extern Texture test_buffers[8];
int test_frame(unsigned number, unsigned w, unsigned h, int stays);
int test_frame_later(unsigned number, unsigned w, unsigned h); // the display hears of it from another thread, later
void test_end(void);
}
static int failed;
#define CHECK(x) do { if (!(x)) printf("FAIL line %d: %s\n", __LINE__, #x), failed = 1; } while (0)

int main() {
    using namespace windfall_desktop;
    unlink(RV_RXD_PATH), unlink(RV_RXD_ACK_PATH);
    constexpr unsigned kAt = 16;
    std::atomic<bool> stop{false}, on{false};
    std::atomic<unsigned> last{0}, torn{0}, backwards{0}, homes{0}, flips{0};
    unsigned lent = 3;
    const auto display = [&] {
        DirectFrames frames;
        int wanted = -1, shown = -1; // buffers; -1: the desktop's own
        double blank = 0;
        const auto now = [] { return double(mach_absolute_time()) / 24e3; };
        const DirectScreen screen{1920, 1080, 7680, RV_RXD_LENT(kAt, 16, lent), [&] { return wanted == shown; },
                                  [&](uint32_t index, uint64_t mc) { CHECK(index < lent && mc == uint64_t(kAt + 16 * index) << 20); wanted = int(index), ++flips; },
                                  [&] { wanted = -1, ++homes; }};
        while (!stop) {
            on = frames.step(screen, mach_absolute_time());
            if (now() - blank >= 2) blank = now(), shown = wanted;
            if (shown >= 0) {
                const Texture &t = test_buffers[1 + shown];
                const unsigned a = t.second, b = t.first;
                if (a != b) ++torn;
                if (a < last) ++backwards;
                last = a;
            }
            usleep(100);
        }
    };
    const auto until = [&](auto what) { for (int i = 0; i < 3000 && !what(); i++) usleep(1000); return what(); };
    for (lent = 2; lent <= 4; lent++) {
        stop = false, last = 0;
        std::thread t(display);
        until([&] { return test_frame(1, 1920, 1080, 1) == 1; });
        CHECK(until([&] { return on.load(); }));
        const unsigned before = flips;
        unsigned lost = 0;
        for (unsigned i = 2; i < 1500; i++) lost += !(i < 750 ? test_frame(i, 1920, 1080, 1) : test_frame_later(i, 1920, 1080));
        CHECK(!lost && flips - before > 100);
        CHECK(until([&] { return last == 1499; })); // the newest frame always gets there
        CHECK(!test_frame(7, 1280, 720, 1));        // another display's
        usleep(1300000);
        CHECK(on && last == 1499); // the desktop stays, though nothing changes
        test_end();
        CHECK(until([&] { return !on; }) && homes == lent - 1);
        stop = true;
        t.join();
        printf("%u buffers: %u frames shown\n", lent, flips - before);
        usleep(300000); // the display's heartbeat ends
        CHECK(!test_frame(8, 1920, 1080, 1));
    }
    CHECK(!torn && !backwards);
    unlink(RV_RXD_PATH), unlink(RV_RXD_ACK_PATH);
    if (failed) return printf("torn %u, backwards %u\n", torn.load(), backwards.load()), 1;
    printf("ok\n");
}
