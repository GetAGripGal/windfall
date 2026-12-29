// SPDX-License-Identifier: MIT
// Frames straight on the card's monitor: a program's side (renderer/metal/rwa/malum_direct.h) and the display's
// (amdgpu/direct_frames.hpp) against each other, in two threads, with a monitor of 500 Hz. Usage: test_direct.sh
#include "direct_frames.hpp"
#include "newest_frame.hpp"
#include <mach/mach_time.h>

#include <atomic>
#include <cstdio>
#include <thread>

extern "C" {
struct Texture { std::atomic<unsigned> first, second; };
extern Texture test_buffers[8];
int test_frame(unsigned number, unsigned w, unsigned h, int stays);
int test_frame_later(unsigned number, unsigned w, unsigned h); // the display hears of it from another thread, later
void test_whole(void); // the last frame is a finished picture
void test_end(void);
}
static int failed;
#define CHECK(x) do { if (!(x)) printf("FAIL line %d: %s\n", __LINE__, #x), failed = 1; } while (0)

// macOS's pictures come faster than the monitor takes them: one is drawn, with every change since the last one, and none queue up
static void test_newest() {
    windfall_desktop::NewestFrame<int> newest;
    decltype(newest)::Taken got;
    int old = 0;
    uint32_t r[1][4] = {{1, 2, 3, 4}};
    CHECK(!newest.take(got));
    CHECK(newest.put(1, r, 1, false, &old) && !old);
    CHECK(newest.take(got) && got.frame == 1 && got.whole); // the first
    CHECK(newest.put(2, r, 1, false, &old) && !old);
    r[0][0] = 9;
    CHECK(!newest.put(3, r, 1, false, &old) && old == 2);
    CHECK(newest.take(got) && got.frame == 3 && !got.whole && got.count == 2 && got.rects[0][0] == 1 && got.rects[1][0] == 9);
    CHECK(!newest.take(got));
    unsigned told = 0;
    for (int i = 4; i < 104; i++) told += newest.put(i, r, 1, false, &old);
    CHECK(told == 1 && newest.take(got) && got.frame == 103 && got.whole); // too many changes to list
    CHECK(newest.put(200, r, 1, false, &old));
    newest.rest(); // a program's own frames are on the monitor
    CHECK(newest.wake() && !newest.wake() && newest.take(got) && got.frame == 200 && got.whole);
    CHECK(!newest.wake());
    CHECK(newest.put(201, r, 1, false, &old) && newest.take(got) && got.whole); // after wake()
    CHECK(newest.put(202, r, 1, false, &old) && newest.take(got) && !got.whole && got.count == 1);
}

int main() {
    using namespace windfall_desktop;
    test_newest();
    unlink(RV_RXD_PATH), unlink(RV_RXD_ACK_PATH);
    constexpr unsigned kAt = 16;
    std::atomic<bool> stop{false}, on{false};
    std::atomic<unsigned> last{0}, torn{0}, backwards{0}, homes{0}, flips{0};
    std::atomic<unsigned> halves{0};
    unsigned lent = 3;
    double settles = 0, atMost = 0;
    bool busy = false; // macOS has a new picture for every refresh, and flips to it as soon as the last flip is done
    const auto display = [&] {
        DirectFrames frames;
        frames.settles = settles, frames.atMost = atMost;
        int wanted = -1, shown = -1; // buffers; -1: the desktop's own
        double blank = 0, stepped = 0;
        const auto now = [] { return double(mach_absolute_time()) / 24e3; };
        const DirectScreen screen{1920, 1080, 7680, RV_RXD_LENT(kAt, 16, lent), [&] { return wanted == shown; },
                                  [&](uint32_t index, uint64_t mc) { CHECK(index < lent && mc == uint64_t(kAt + 16 * index) << 20); wanted = int(index), ++flips; },
                                  [&] { wanted = -1, ++homes; }};
        while (!stop) {
            if (!busy || on || frames.waiting || now() - stepped >= 50) on = frames.step(screen, mach_absolute_time()), stepped = now();
            if (now() - blank >= 2) blank = now(), shown = wanted;
            if (busy && !on && !frames.waiting && wanted == shown) wanted = wanted == -1 ? -2 : -1;
            if (shown >= 0) {
                const Texture &t = test_buffers[1 + shown];
                const unsigned a = t.second, b = t.first;
                if (a != b) ++torn;
                if (a < last) ++backwards;
                if (a != last && a % 2) ++halves;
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
    // The desktop's pictures in two steps: an odd number is half a picture
    lent = 3, settles = 0.05, atMost = 0.5, stop = false, last = 0;
    std::thread t(display);
    CHECK(until([&] { return test_frame(2, 1920, 1080, 1) == 1; }) && until([&] { return last == 2; }));
    halves = 0;
    const unsigned before = flips;
    for (unsigned i = 3; i < 43; i += 2) {
        CHECK(test_frame(i, 1920, 1080, 1));
        usleep(5000);
        CHECK(test_frame(i + 1, 1920, 1080, 1));
        usleep(95000);
    }
    CHECK(last == 42 && !halves && flips - before == 20);
    for (unsigned i = 43; i < 443; i++) usleep(test_frame(i, 1920, 1080, 1) ? 3000 : 0); // never quiet
    CHECK(flips - before > 21);
    test_end();
    stop = true;
    t.join();
    // The renderer says which are finished: no fixed wait, whether the steps are far apart or the next picture has begun
    for (lent = 4; lent >= 3; lent--) { // not three again at once: the renderer makes its file anew only for another number
        usleep(300000);
        settles = 0.001, atMost = 0.2, stop = false, last = 0;
        std::thread w(display);
        CHECK(until([&] { return test_frame(2, 1920, 1080, 1) == 1; }) && until([&] { return last == 2; }));
        test_whole();
        halves = 0;
        const unsigned start = flips;
        for (unsigned i = 3; i < 203; i += 2) {
            CHECK(test_frame(i, 1920, 1080, 1));
            usleep(i < 103 ? 12000 : 3000);
            CHECK(test_frame(i + 1, 1920, 1080, 1));
            test_whole();
            if (i < 103) usleep(8000);
            CHECK(i >= 103 || last == i + 1);
        }
        CHECK(until([&] { return last == 202; }) && !halves && flips - start > 80);
        printf("finished pictures: %u of 100 shown, %u unfinished\n", flips - start, halves.load());
        CHECK(test_frame(203, 1920, 1080, 1) && until([&] { return last == 203; })); // it never says so: shown all the same
        test_end();
        stop = true;
        w.join();
    }
    // A program gets the monitor although the desktop's own pictures never leave it a free moment
    usleep(300000);
    lent = 4, settles = atMost = 0, busy = true, stop = false, last = 0;
    std::thread b(display);
    until([&] { return test_frame(2, 1920, 1080, 0) == 1; });
    bool got = false;
    for (unsigned i = 3; i < 303 && !(got = on); i++) test_frame(i, 1920, 1080, 0), usleep(3000);
    CHECK(got);
    test_end();
    stop = true;
    b.join();
    CHECK(!torn && !backwards);
    unlink(RV_RXD_PATH), unlink(RV_RXD_ACK_PATH);
    if (failed) return printf("torn %u, backwards %u\n", torn.load(), backwards.load()), 1;
    printf("ok\n");
}
