// SPDX-License-Identifier: MIT
#include "screen.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <utility>

namespace windfall::nvidia {
namespace {
bool same(const Mode &a, const Mode &b) { return a.clock == b.clock && a.htotal == b.htotal && a.vtotal == b.vtotal && a.hdisplay == b.hdisplay && a.vdisplay == b.vdisplay; }
uint32_t pitch_of(uint32_t width) { return (width + 63) / 64 * 64 * 4; } // as the renderer's
} // namespace

bool Screen::fits(uint32_t width, uint32_t height) const { return width && height && uint64_t(pitch_of(width)) * height <= uint64_t(mib_) << 20; }
uint32_t Screen::pitch() const { return pitch_of(width_); }

Screen::Screen(Compute &compute, Display &display, uint32_t bufferMiB, bool far, uint32_t buffers)
    : c_(compute), d_(display), mib_(bufferMiB), count_(buffers) {
    const auto area = c_.show_area(uint64_t(count_) * mib_ << 20, kGlyphs * WF_GLYPH_SIDE * WF_GLYPH_SIDE * 4, far);
    buffers_ = area.pictures, glyph_ = area.rest;
}
Display::Picture Screen::picture(uint32_t slot) const { return {buffers_ + (uint64_t(slot) * mib_ << 20), width_, height_, pitch_of(width_)}; }

bool Screen::set(const Mode &m) {
    if (width_ > m.hdisplay || height_ > m.vdisplay) return false; // the display engine only enlarges
    host_.hold();
    now_ = m;
    try {
        d_.show(output_, m, picture(shown_ ? shown_ - 1 : 0));
        dark_ = false;
    } catch (const Error &e) {
        host_.shown(m.millihertz()); // macOS doesn't wait for the monitor
        if (!output_.display_port()) throw;
        if (!dark_) printf("the monitor stays dark for now: %s\n", e.what()), fflush(stdout);
        return dark_ = true;
    }
    last_ = {}; // the pointer is hidden again
    host_.shown(m.millihertz());
    printf("the desktop, %ux%u, is on %s at %ux%u, %.2f Hz\n", width_, height_, output_.name().c_str(), m.hdisplay, m.vdisplay, m.millihertz() / 1e3);
    if (const DpLink link = d_.link(); link.lanes) printf("its link: %u lanes at %.2f Gbit/s\n", link.lanes, link.rate * 0.27);
    printf(d_.sound() ? "the monitor can play sound\n" : "the monitor has no sound\n");
    fflush(stdout);
    return true;
}

const Display::Output *Screen::find(const std::vector<Display::Output> &outputs) const {
    const auto o = std::find_if(outputs.begin(), outputs.end(), [&](const auto &x) { return x.connected && x.monitorKnown && (port_ == Any || x.hdmi_port() == (port_ == Hdmi)); });
    return o == outputs.end() ? nullptr : &*o;
}
void Screen::take(const Display::Output &o) {
    output_ = o;
    modes_.clear();
    for (const Mode &m : output_.monitor.modes)
        if (output_.can_send(m) && fits(m.hdisplay, m.vdisplay) && m.hdisplay >= 640 && m.vdisplay >= 480 && modes_.size() < WF_DISPLAY_MAX_MODES) modes_.push_back(m);
}

// A monitor that is pulled out, and the next one, which may be another or on another port. The card goes on sending its picture
// meanwhile
void Screen::look_for_monitor(bool told) {
    if (!gone_) {
        if (d_.connected(output_) && (!told || d_.same_monitor(output_))) return;
        gone_ = true;
        printf("the monitor %s is gone from %s\n", output_.monitor.name, output_.name().c_str()), fflush(stdout);
        return;
    }
    try {
        const auto outputs = d_.outputs();
        const auto *const o = find(outputs);
        if (!o) return;
        if (o->id == output_.id && !memcmp(o->edid, output_.edid, sizeof o->edid)) {
            set(now_); // it may have forgotten its link, or that it can play sound
        } else {
            take(*o);
            printf("the monitor %s is on %s now\n", output_.monitor.name, output_.name().c_str()), fflush(stdout);
            offered_ = modes_.empty(); // macOS gets its modes, and picks one
            bool lit = false;
            for (const bool exactly : {true, false})
                for (const Mode &m : modes_)
                    if (!lit && (!exactly || (m.hdisplay == width_ && m.vdisplay == height_))) lit = set(m);
            if (!lit) d_.hide(), dark_ = true;
        }
        gone_ = false;
    } catch (const Error &e) { // pulled out again, or not ready yet
        printf("the monitor isn't ready: %s\n", e.what()), fflush(stdout);
    }
}

bool Screen::begin(ScreenHost host, Port port) {
    host_ = std::move(host), port_ = port;
    const auto outputs = d_.outputs();
    const auto *const o = find(outputs);
    if (!o) {
        if (!std::exchange(told_none_, true)) printf("no monitor on %s\n", port == Hdmi ? "HDMI" : port == DisplayPort ? "DisplayPort" : "the card");
        return false;
    }
    take(*o);
    if (host_.choose) {
        if (modes_.empty()) return printf("no picture on the card: %s has no mode that this can send\n", output_.monitor.name), false;
        const Mode m = modes_[std::min(host_.choose(modes_), modes_.size() - 1)];
        width_ = m.hdisplay, height_ = m.vdisplay;
        d_.draw_black(picture(0));
        d_.pointer_image(glyph_);
        return set(m);
    }
    const ScreenHost::Pick pick = host_.wanted();
    served_ = pick.serial;
    width_ = pick.width;
    height_ = pick.height;
    if (!fits(width_, height_)) return printf("no picture on the card: macOS draws %ux%u\n", width_, height_), false;
    d_.draw_black(picture(0));
    d_.pointer_image(glyph_);
    for (const bool exactly : {true, false})
        for (const Mode &m : modes_)
            if ((!exactly || (m.hdisplay == width_ && m.vdisplay == height_)) && set(m)) return true;
    printf("no picture on the card: no mode of %s's is as large as macOS's %ux%u\n", output_.monitor.name, width_, height_);
    return false;
}

void Screen::tick() {
    if (!now_.clock) return;
    const ScreenHost::State s = host_.state(glyph_);
    if (host_.next && before_ && (dark_ || d_.settled())) before_ = 0;
    const uint32_t reads = 1u << shown_ | 1u << before_; // bit 0: none
    const uint32_t next = host_.next ? host_.next(reads, shown_, s.slot) : s.slot;
    if (next && next <= count_ && next != shown_ && (dark_ || d_.flip(picture(next - 1)))) before_ = shown_, shown_ = next, frames_ += !dark_;
    if ((s.pointer != last_.pointer || (s.pointer && (s.x != last_.x || s.y != last_.y))) && !dark_ && d_.pointer(s.pointer, s.x, s.y)) last_ = s;
    changed_ |= d_.changed();
    // Asking whether there is a monitor takes 50 ms over HDMI, three frames, so while one shows a picture, that's done only when
    // the firmware tells of a change. DisplayPort's link is quicker to look at: that's also done every 32 s
    const bool ask = ++ticks_ % 1024 == 0, seldom = d_.tells() && ticks_ % 32768;
    const bool told = ask && changed_ & output_.id;
    if (ask) changed_ = 0;
    if (ask && (gone_ || told || !d_.tells())) look_for_monitor(told);
    if (!gone_ && (told || (ticks_ % 2048 == 0 && (dark_ || !seldom))) && d_.lost(output_)) { // a monitor that was off has forgotten its link
        if (!dark_) printf("the monitor has lost its link\n");
        set(now_);
        return;
    }
    if (host_.taken && shown_ != told_ && (dark_ || d_.settled())) host_.taken(told_ = shown_);
    if (host_.choose) return;
    if (!shown_ || gone_ || ticks_ % 16) return;
    if (!offered_) { // only now: macOS draws anew for the monitor's modes, and by now the renderer's frames come here
        offered_ = true;
        wf_display d{};
        d.count = uint32_t(modes_.size());
        memcpy(d.edid, output_.edid, sizeof d.edid);
        for (size_t i = 0; i < modes_.size(); i++) {
            const Mode &m = modes_[i];
            d.modes[i] = {m.clock, m.hdisplay, m.hsync_start, m.hsync_end, m.htotal, m.vdisplay, m.vsync_start, m.vsync_end, m.vtotal, uint32_t(m.nhsync) | uint32_t(m.nvsync) << 1};
        }
        host_.modes(d);
        return;
    }
    const ScreenHost::Pick pick = host_.wanted();
    const bool resized = (pick.width != width_ || pick.height != height_) && fits(pick.width, pick.height);
    if (pick.serial == served_ && !resized) return;
    served_ = pick.serial;
    if (resized) width_ = pick.width, height_ = pick.height;
    const Mode want = pick.index < modes_.size() ? modes_[pick.index] : now_;
    if ((resized || !same(want, now_)) && !set(want)) printf("%ux%u frames don't fit the mode %ux%u\n", width_, height_, want.hdisplay, want.vdisplay), fflush(stdout);
}

} // namespace windfall::nvidia
