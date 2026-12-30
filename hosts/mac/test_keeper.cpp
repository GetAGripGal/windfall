// SPDX-License-Identifier: MIT
// keeper.hpp against a made-up Mac: sleeps, wakes, docks that come back late, and stops at every moment. Run by test.sh.
#include "keeper.hpp"

#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <vector>

using namespace windfall::mac;
namespace {
std::atomic<int> g_failed{0}, g_checks{0};
#define CHECK(x) (g_checks++, (x) ? void() : void((g_failed++, printf("FAILED line %d: %s\n", __LINE__, #x))))

struct Mac {
    std::mutex lock;
    std::string order; // S start, s a start that fails, X stop, x a stop that fails, A allowed to sleep, + and - kept awake or not
    std::atomic<int> failingStarts{0}, startTime{0}, stopTime{0};
    std::atomic<bool> stopFails{false}, present{true}, running{false}, lost{false};
    std::atomic<uint64_t> work{0};
    std::atomic<bool> ended{false};
    int result = -1;
    Keeper keeper;
    std::thread thread;

    void add(char c) { const std::lock_guard g(lock); order += c; }
    std::string so_far() { const std::lock_guard g(lock); return order; }
    static void pause(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
    KeeperHost host() {
        return {[this] {
                    CHECK(!running && present);
                    pause(startTime);
                    if (failingStarts > 0) return failingStarts--, add('s'), false;
                    return running = true, add('S'), true;
                },
                [this] {
                    pause(stopTime);
                    running = false;
                    return add(stopFails ? 'x' : 'X'), !stopFails;
                },
                [this] { return present.load(); },
                [this]() -> std::optional<uint64_t> { if (lost) return {}; return work.load(); },
                [this](bool on) { add(on ? '+' : '-'); }, [](const char *) {}};
    }
    Mac(int fails = 0, int startMs = 0, int64_t idle = 150) : failingStarts(fails), startTime(startMs), keeper(host(), {10, idle, 400, 10, {0, 20, 40, 60}}) {
        thread = std::thread([this] { result = keeper.run(); ended = true; });
    }
    ~Mac() { if (thread.joinable()) keeper.quit(), thread.join(); }
    void sleep() { keeper.will_sleep([this] { CHECK(!running); add('A'); }); }
    bool until(const std::string &want) {
        for (int i = 0; i < 400; i++, pause(5)) if (so_far() == want) return true;
        return printf("  got %s, want %s\n", so_far().c_str(), want.c_str()), false;
    }
    int end() {
        for (int i = 0; i < 400 && !ended; i++) pause(5);
        CHECK(ended);
        if (!ended) keeper.quit();
        return thread.join(), result;
    }
};
} // namespace

int main() {
    { // a server that is killed lets go of its lock
        char path[] = "/tmp/windfall-keeper-test.XXXXXX";
        close(mkstemp(path));
        CHECK(!lock_held(path));
        int told[2];
        CHECK(!pipe(told));
        const pid_t server = fork();
        if (!server) {
            const int file = open(path, O_RDONLY);
            if (flock(file, LOCK_EX | LOCK_NB) || write(told[1], "x", 1) != 1) _exit(1);
            for (;;) pause();
        }
        char c;
        CHECK(read(told[0], &c, 1) == 1 && lock_held(path) && lock_held(path));
        kill(server, SIGKILL);
        waitpid(server, nullptr, 0);
        CHECK(!lock_held(path));
        unlink(path);
        CHECK(!lock_held(path));
    }
    { // the usual course
        Mac m;
        CHECK(m.until("S"));
        m.sleep();
        CHECK(m.until("SXA"));
        m.keeper.woke();
        CHECK(m.until("SXAS"));
        m.keeper.quit();
        CHECK(m.end() == 0 && m.so_far() == "SXASX");
    }
    { // always awake while the card runs, and not while it is stopped
        Mac m(0, 0, KeeperTimes::kAlways);
        CHECK(m.until("S+"));
        Mac::pause(200);
        CHECK(m.so_far() == "S+");
        m.sleep();
        CHECK(m.until("S+-XA"));
        m.keeper.woke();
        CHECK(m.until("S+-XAS+"));
        m.keeper.quit();
        CHECK(m.end() == 0 && m.so_far() == "S+-XAS+-X");
    }
    { // macOS asks for sleep twice without a full wake between, as in dark wake: each gets an answer, the card stays off
        Mac m;
        CHECK(m.until("S"));
        m.sleep();
        CHECK(m.until("SXA"));
        m.sleep();
        CHECK(m.until("SXAA"));
        m.keeper.quit();
        CHECK(m.end() == 0 && m.so_far() == "SXAA");
    }
    { // sleep while the card starts: it is stopped right after
        Mac m(0, 60);
        m.sleep();
        CHECK(m.until("SXA"));
        m.keeper.woke();
        CHECK(m.until("SXAS"));
    }
    { // a start so slow that the Mac slept and woke meanwhile: the card is started afresh
        Mac m(0, 60);
        m.sleep();
        m.keeper.woke();
        CHECK(m.until("SXAS"));
    }
    { // sleep, wake and sleep again while the card stops: both answered, and never while it runs
        Mac m;
        m.stopTime = 60;
        CHECK(m.until("S"));
        m.sleep();
        Mac::pause(20);
        m.keeper.woke();
        m.keeper.will_sleep([&] { m.add('B'); });
        CHECK(m.until("SXAB"));
        m.keeper.woke();
        CHECK(m.until("SXABS"));
    }
    { // the dock comes back late, and the first two starts fail
        Mac m;
        CHECK(m.until("S"));
        m.sleep();
        CHECK(m.until("SXA"));
        m.present = false, m.failingStarts = 2;
        m.keeper.woke();
        Mac::pause(60);
        CHECK(m.so_far() == "SXA");
        m.present = true;
        CHECK(m.until("SXAssS"));
    }
    { // sleep while it waits for the dock
        Mac m;
        CHECK(m.until("S"));
        m.sleep();
        CHECK(m.until("SXA"));
        m.present = false;
        m.keeper.woke();
        Mac::pause(30);
        m.sleep();
        CHECK(m.until("SXAA"));
        m.present = true;
        m.keeper.woke();
        CHECK(m.until("SXAAS"));
    }
    { // the dock never comes back
        Mac m;
        CHECK(m.until("S"));
        m.sleep();
        CHECK(m.until("SXA"));
        m.present = false;
        m.keeper.woke();
        CHECK(m.end() == 1 && m.so_far() == "SXA");
    }
    { // no start works after the wake
        Mac m;
        CHECK(m.until("S"));
        m.sleep();
        CHECK(m.until("SXA"));
        m.failingStarts = 100;
        m.keeper.woke();
        CHECK(m.end() == 1 && m.so_far() == "SXAssss");
    }
    { // a first start that fails, a stop that isn't clean, a card that is unplugged
        Mac m(1);
        CHECK(m.end() == 1 && m.so_far() == "s");
        Mac n;
        n.stopFails = true;
        CHECK(n.until("S"));
        n.sleep();
        CHECK(n.until("SxA")); // the Mac still may sleep
        n.keeper.woke();
        CHECK(n.until("SxAS")); // the start resets the card
        n.keeper.quit();
        CHECK(n.end() == 1);
        Mac o;
        CHECK(o.until("S"));
        o.lost = true;
        CHECK(o.end() == 1 && o.so_far() == "S");
    }
    { // the Mac stays awake while there is work, and a while longer
        Mac m;
        CHECK(m.until("S"));
        Mac::pause(40);
        CHECK(m.so_far() == "S");
        for (int i = 0; i < 40; i++) m.work++, Mac::pause(10);
        CHECK(m.so_far() == "S+");
        CHECK(m.until("S+-"));
        m.work++;
        CHECK(m.until("S+-+"));
        m.sleep(); // the user's own
        CHECK(m.until("S+-+-XA"));
    }
    { // stopped in the middle of a sleep's stop
        Mac m;
        m.stopTime = 60;
        CHECK(m.until("S"));
        m.sleep();
        Mac::pause(20);
        m.keeper.quit();
        CHECK(m.end() == 0 && m.so_far() == "SXA");
    }
    printf("the keeper: %d of %d checks passed\n", g_checks - g_failed, g_checks.load());
    return g_failed ? 1 : 0;
}
