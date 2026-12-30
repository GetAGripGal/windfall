// SPDX-License-Identifier: MIT
// Which of the monitor's buffers `windfall-nvidia desktop` copies the Mac's next picture into, and what each one lacks. With
// three to choose from, a picture is copied as soon as it comes and waits for the monitor there, so that a late one still
// makes the next refresh. With two, the copy has to wait until the monitor has taken the picture before.
#pragma once
#include <cstdint>
#include <cstring>

namespace windfall::nvidia {

class MacBuffers {
public:
    static constexpr uint32_t kFirst = 2, kMost = 7, kRects = 64; // slot 1 stays black
    struct Rects {
        bool whole = true;
        uint32_t count = 0, at[kRects][4]; // x, y, w, h
        void add(const uint32_t (*from)[4], uint32_t n) {
            if (whole || count + n > kRects) return void(whole = true);
            if (n) memcpy(at[count], from, sizeof at[0] * n), count += n;
        }
    };
    explicit MacBuffers(uint32_t slots = kFirst + 1) : last_(slots < kFirst + kMost ? slots : kFirst + kMost - 1) {}

    // The slot for the next picture; 0: none is free. wanted: the one the monitor was told to show, taken: the one it shows
    uint32_t next(uint32_t wanted, uint32_t taken) const {
        if (queued_) return queued_; // nobody has seen it
        for (uint32_t s = kFirst; s <= last_; s++)
            if (s != wanted && s != taken) return s;
        return 0;
    }
    // All that `slot` lacks once the picture with these changes is there
    Rects lacks(uint32_t slot, const uint32_t (*rects)[4], uint32_t count) const {
        Rects r = lacks_[slot - kFirst];
        r.add(rects, count);
        return r;
    }
    // The picture is in `slot`
    void copied(uint32_t slot, const uint32_t (*rects)[4], uint32_t count) {
        for (uint32_t s = kFirst; s <= last_; s++)
            if (s != slot) lacks_[s - kFirst].add(rects, count);
        lacks_[slot - kFirst].whole = false, lacks_[slot - kFirst].count = 0;
        queued_ = slot;
    }
    // The slot to show now; 0: none, or the monitor is still on its way to the last one
    uint32_t show(uint32_t wanted, uint32_t taken) {
        if (!queued_ || wanted != taken) return 0;
        const uint32_t s = queued_;
        queued_ = 0;
        return s;
    }
    bool queued() const { return queued_; }
    void forget() { // somebody else has written into them
        for (Rects &r : lacks_) r.whole = true, r.count = 0;
        queued_ = 0;
    }

private:
    uint32_t last_, queued_ = 0;
    Rects lacks_[kMost];
};

} // namespace windfall::nvidia
