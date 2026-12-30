// SPDX-License-Identifier: MIT
#pragma once
// What windfall-keeper does and when, without macOS: test_keeper.cpp runs it on any computer.
// One thread, run()'s, starts and stops the card. The others only tell it what is about to happen.
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <fcntl.h>
#include <functional>
#include <mutex>
#include <optional>
#include <sys/file.h>
#include <unistd.h>
#include <utility>

namespace windfall::mac {

// Whether a program holds this lock, as `windfall-nvidia serve` does with /tmp/windfall-nvidia.lock until it ends, however it ends
inline bool lock_held(const char *path) {
    const int file = open(path, O_RDONLY | O_CLOEXEC);
    if (file < 0) return false;
    const bool held = flock(file, LOCK_SH | LOCK_NB) != 0;
    close(file);
    return held;
}

struct KeeperHost {
    std::function<bool()> start, stop;          // the card, until it is done
    std::function<bool()> present;              // the driver has the card
    std::function<std::optional<uint64_t>()> work; // submissions so far, or nothing: the card doesn't run any more
    std::function<void(bool)> awake;            // whether the Mac may not go to sleep by itself
    std::function<void(const char *)> log;
};
struct KeeperTimes { // in milliseconds
    static constexpr int64_t kAlways = -1;
    int64_t look = 5000, idle = 60000;          // how often to look for work, and how long the Mac stays awake after some. kAlways: while the card runs
    int64_t dock = 60000, poll = 500;           // how long the card may take to come back after a sleep
    int64_t retries[4] = {0, 5000, 15000, 30000};
};

class Keeper {
public:
    explicit Keeper(KeeperHost host, KeeperTimes times = {}) : host_(std::move(host)), times_(times) {}

    // Until quit() or the card is lost. 0: the card is stopped.
    int run() {
        if (!host_.start()) return host_.log("the card did not start"), 1;
        host_.log("the card is running, and is stopped before the Mac sleeps, restarts or shuts down");
        bool running = true;
        std::optional<uint64_t> last = host_.work();
        auto busy = Clock::now() - ms(times_.idle);
        bool awake = false;
        const auto keep_awake = [&](bool on) {
            if (std::exchange(awake, on) != on) host_.awake(on);
        };
        int missing = 0;
        for (;;) {
            wait(times_.look, Run);
            const auto [want, allow] = wanted();
            if (want != Run || allow) { // allow with Run: the Mac slept and woke while a start or stop took too long
                keep_awake(false);
                if (running) {
                    host_.log(want == Quit ? "asked to stop" : "the Mac goes to sleep");
                    running = false;
                    stopped_ = host_.stop();
                    host_.log(stopped_ ? "the card is stopped" : "the card did not stop cleanly");
                }
                if (allow) allow();
                if (want == Quit) return stopped_ ? 0 : 1;
                if (want == Sleep) wait(kForever, Sleep);
                continue;
            }
            if (!running) {
                host_.log("the Mac is awake again");
                if (!bring_back(running)) return host_.log("the card did not come back: unplug the dock's USB4 cable for a few seconds or switch its power off and on, then './windfall-mac start'"), 1;
                if (running) host_.log("the card is running again"), last = host_.work(), missing = 0;
                continue;
            }
            const auto now = host_.work();
            if (!now) {
                if (++missing < 3) continue;
                keep_awake(false);
                host_.log("the card doesn't run any more");
                return 1;
            }
            missing = 0;
            if (now != last) busy = Clock::now();
            last = now;
            keep_awake(times_.idle == KeeperTimes::kAlways || Clock::now() - busy < ms(times_.idle));
        }
    }

    // allow is called once the card is stopped, from run()'s thread, or at once if there is nothing more to wait for
    void will_sleep(std::function<void()> allow) { tell(Sleep, std::move(allow)); }
    void woke() { tell(Run, {}); }
    void quit() { tell(Quit, {}); }

private:
    using Clock = std::chrono::steady_clock;
    using ms = std::chrono::milliseconds;
    enum Want { Run, Sleep, Quit };
    static constexpr int64_t kForever = -1;

    void tell(Want want, std::function<void()> allow) {
        {
            const std::lock_guard lock(mutex_);
            if (want_ != Quit) want_ = want;
            if (allow) std::swap(allow, allow_); // an older one still there is answered now: macOS waits for each
        }
        changed_.notify_all();
        if (allow) allow();
    }
    std::pair<Want, std::function<void()>> wanted() {
        const std::lock_guard lock(mutex_);
        return {want_, std::exchange(allow_, {})};
    }
    // Returns early, with true, once something else than `as` is wanted, or somebody waits for an answer
    bool wait(int64_t time, Want as) {
        std::unique_lock lock(mutex_);
        const auto other = [&] { return want_ != as || allow_; };
        if (time == kForever) return changed_.wait(lock, other), true;
        return changed_.wait_for(lock, ms(time), other);
    }
    // false: given up. A sleep or a stop in the meantime ends it too, with `running` as it was.
    bool bring_back(bool &running) {
        const auto end = Clock::now() + ms(times_.dock);
        while (!host_.present()) {
            if (Clock::now() >= end) return host_.log("the card isn't there (is the dock on and connected?)"), false;
            if (wait(times_.poll, Run)) return true;
        }
        for (const int64_t pause : times_.retries) {
            if (wait(pause, Run)) return true;
            if ((running = host_.start())) return true;
        }
        return false;
    }

    const KeeperHost host_;
    const KeeperTimes times_;
    std::mutex mutex_;
    std::condition_variable changed_;
    Want want_ = Run;
    bool stopped_ = true;
    std::function<void()> allow_;
};

} // namespace windfall::mac
