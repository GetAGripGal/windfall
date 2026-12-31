// SPDX-License-Identifier: MIT
#include "second_screen.hpp"

#include <cstdio>
#include <utility>

namespace windfall::displays {
namespace {
constexpr uint32_t kLook = 4; // ticks until a new frame is looked for
uint32_t bit(uint32_t slot) { return slot ? 1u << (slot - 1) : 0; }
} // namespace

bool SecondScreen::resize(uint32_t width, uint32_t height) {
    if (handle_ && width == width_ && height == height_) return true;
    stop();
    if (handle_) host_.release(std::exchange(handle_, 0));
    width_ = width, height_ = height, pitch_ = (width * 4 + 255) & ~255u;
    frame_ = (uint64_t(pitch_) * height + 0xfffff) & ~uint64_t(0xfffff);
    if (host_.allocate(frame_ * kFrames, handle_, bus_)) return true;
    printf("no memory for the frames of the host's second screen\n"), fflush(stdout);
    handle_ = 0, off_ = true;
    return false;
}

void SecondScreen::stop() {
    uint64_t held = 0;
    if (std::exchange(given_, false)) host_.show(0, 0, 0, 0, held);
    host_.holds(0);
    newest_ = kFrames, held_ = 0, copied_ = 0;
}

void SecondScreen::tick(uint64_t pictures, uint64_t step) {
    if (off_) return;
    if (copying_) {
        if (!c_->done()) return;
        copying_ = false;
        if (!host_.show(handle_ + next_ * frame_, width_, height_, pitch_, held_)) {
            printf("the kernel refused a frame for the host's second screen\n"), fflush(stdout);
            stop(), off_ = true;
            return;
        }
        if (!std::exchange(given_, true) && !copies_) printf("the host's second screen shows the first display, %ux%u\n", width_, height_), fflush(stdout);
        newest_ = next_, copied_ = slot_, copies_++;
        host_.holds(bit(copied_)); // so a buffer with another number is another frame
        return;
    }
    if (rest_) return void(rest_--);
    rest_ = kLook - 1;
    Mirror::Drawn d = host_.drawn();
    if (!d.runs && given_) return stop(); // the host shows WindowServer's own pictures again
    if (!d.slot || d.slot == copied_ || !d.width || !d.height) return;
    const uint32_t slot = d.slot, width = d.width, height = d.height, from = (width + 63) / 64 * 64 * 4;
    if (uint64_t(from) * height > step || !resize(width, height)) return;
    host_.holds(bit(copied_) | bit(slot));
    d = host_.drawn(); // the renderer may have taken the buffer just before
    next_ = 0;
    while (next_ == newest_ || (held_ && handle_ + next_ * frame_ == held_)) next_++;
    const bool whole = frame_ * kFrames <= Copier::kMostPicture; // then the card's page tables stay as they are
    uint64_t to = d.slot == slot && d.width == width && d.height == height
                      ? c_->host(Copier::Host::Target, bus_ + (whole ? 0 : next_ * frame_), whole ? frame_ * kFrames : frame_) : 0;
    if (!to) return host_.holds(bit(copied_));
    if (whole) to += next_ * frame_;
    c_->rows(c_->vram(pictures + (slot - 1) * step), from, to, pitch_, width * 4, height);
    slot_ = slot;
    c_->start();
    copying_ = true;
}

} // namespace windfall::displays
