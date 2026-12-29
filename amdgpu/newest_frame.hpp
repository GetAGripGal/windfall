// SPDX-License-Identifier: MIT
// The newest picture that came, with all that changed since the last one that was drawn. One thread puts them in as fast as they
// come, another draws when the monitor is ready: pictures that are too many for it are left out, and never wait in a queue.
#pragma once
#include <cstdint>
#include <cstring>
#include <mutex>

namespace windfall_desktop {

template <class Frame> class NewestFrame {
public:
    static constexpr unsigned kRects = 64;
    struct Taken {
        Frame frame{};
        bool whole = true; // the rectangles don't say what changed
        unsigned count = 0;
        uint32_t rects[kRects][4]; // x, y, w, h
    };
    // `old`: a frame that nobody drew, to be released, or Frame{}. True: nobody has been told to draw yet
    bool put(Frame f, const uint32_t (*rects)[4], unsigned count, bool whole, Frame *old) {
        const std::lock_guard hold(lock_);
        *old = next_.frame;
        next_.frame = f;
        if (whole || next_.count + count > kRects) next_.whole = true;
        else if (count) memcpy(next_.rects[next_.count], rects, sizeof rects[0] * count), next_.count += count;
        return tell();
    }
    // The drawer has what there is, and is told again of the next one. False: nothing
    bool take(Taken &to) {
        const std::lock_guard hold(lock_);
        told_ = false;
        if (next_.frame == Frame{}) return false;
        to = next_;
        next_.frame = Frame{}, next_.whole = false, next_.count = 0;
        return true;
    }
    // Something else is on the monitor: the drawer leaves the frame here, and the next one it takes is whole
    void rest() {
        const std::lock_guard hold(lock_);
        told_ = false, next_.whole = true;
    }
    // Back from there. True: a frame is here, and nobody has been told to draw it
    bool wake() {
        const std::lock_guard hold(lock_);
        next_.whole = true;
        return next_.frame != Frame{} && tell();
    }

private:
    bool tell() {
        const bool was = told_;
        told_ = true;
        return !was;
    }
    std::mutex lock_;
    Taken next_;
    bool told_ = false;
};

} // namespace windfall_desktop
