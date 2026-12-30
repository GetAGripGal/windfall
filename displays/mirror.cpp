// SPDX-License-Identifier: MIT
#include "mirror.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace windfall::displays {
namespace {
// A picture is copied once per flip, and again now and then. A display that never flips is drawn in place: 30 times a second.
constexpr uint64_t kAgain = 1000000, kInPlace = 33333, kPointerAgain = 100000;
} // namespace

Mirror::Mirror(std::unique_ptr<Copier> copier, Host host, const Mode &size) : c_(std::move(copier)), host_(std::move(host)), size_(size) {}

ScreenHost Mirror::screen_host(const Screen &screen) {
    screen_ = &screen;
    ScreenHost h;
    width_ = height_ = displayWidth_ = displayHeight_ = modeWidth_ = modeHeight_ = rate_ = 0;
    if (View v; host_.look(v) && v.width && v.height) width_ = displayWidth_ = modeWidth_ = v.width, height_ = displayHeight_ = modeHeight_ = v.height, rate_ = v.rate;
    else if (host_.gone && host_.modes) h.modesFirst = true;
    else fail("the host shows nothing yet");
    modes_.clear();
    last_ = {}, drawn_ = {}, any_ = false, pointer_ = false, next_ = 0, taken_ = 0, slot_ = screen.black();
    h.modes = [this](const wf_display &d) {
        modes_.assign(d.modes, d.modes + d.count);
        if (!host_.modes || modes_.empty()) return;
        if (host_.own) { // it takes all modes. The first is the monitor's preferred size at the highest rate, or what was asked for
            wf_display all = d;
            const auto rate = [](const wf_mode &x) { return Mode{x.clock, 0, 0, 0, x.htotal, 0, 0, 0, x.vtotal, false, false}.millihertz(); };
            const uint32_t w = size_.hdisplay ? size_.hdisplay : modes_[0].hdisplay, h = size_.hdisplay ? size_.vdisplay : modes_[0].vdisplay;
            uint32_t best = 0;
            for (uint32_t i = 0; i < modes_.size(); i++)
                if (modes_[i].hdisplay == w && modes_[i].vdisplay == h && (modes_[best].hdisplay != w || modes_[best].vdisplay != h || rate(modes_[i]) > rate(modes_[best]))) best = i;
            std::rotate(all.modes, all.modes + best, all.modes + best + 1);
            if (!width_) {
                width_ = modeWidth_ = modes_[best].hdisplay, height_ = modeHeight_ = modes_[best].vdisplay; // until the display exists
                rate_ = rate(modes_[best]);
            }
            return host_.modes(all);
        }
        // The host takes the first size in the EDID. 4K would come at 20 to 25 pictures a second over the Pi's one PCIe lane
        wf_display one = d;
        const auto small = std::find_if(modes_.begin(), modes_.end(), [&](const wf_mode &x) {
            return size_.hdisplay ? x.hdisplay == size_.hdisplay && x.vdisplay == size_.vdisplay : uint32_t(x.hdisplay) * x.vdisplay <= 2560 * 1440;
        });
        const wf_mode &m = small == modes_.end() ? modes_[0] : *small;
        const Mode first{m.clock, uint16_t(m.hdisplay), uint16_t(m.hsync_start), uint16_t(m.hsync_end), uint16_t(m.htotal),
                         uint16_t(m.vdisplay), uint16_t(m.vsync_start), uint16_t(m.vsync_end), uint16_t(m.vtotal), bool(m.negative & 1), bool(m.negative & 2)};
        one_mode_edid(d.edid, first, one.edid);
        if (!width_) width_ = modeWidth_ = first.hdisplay, height_ = modeHeight_ = first.vdisplay; // until the display exists
        displayWidth_ = displayHeight_ = 0;
        host_.modes(one);
    };
    h.wanted = [this] { return wanted(); };
    h.hold = [] {};
    h.shown = [](uint32_t) {};
    h.state = [this](uint64_t glyph) { return state(glyph); };
    h.holds = host_.holds, h.gone = host_.gone;
    h.taken = [this](uint32_t slot) { taken_ = slot; };
    return h;
}

bool Mirror::look(View &v) {
    if (!host_.look(v)) return false;
    if (host_.own) displayWidth_ = v.width, displayHeight_ = v.height;
    else displayWidth_ = std::max(displayWidth_, v.width), displayHeight_ = std::max(displayHeight_, v.height);
    const Drawn d = host_.drawn ? host_.drawn(v.surface) : Drawn{};
    if (d.slot && !said_) said_ = true, printf("the card draws the desktop, and nothing is copied from the host\n"), fflush(stdout);
    if (drawn_.runs && !d.runs) any_ = false; // the host's own picture again
    if (d.slot || !d.runs) drawn_ = d;
    else drawn_.runs = true, drawn_.slot = 0;
    if (drawn_.runs && drawn_.width) v.width = drawn_.width, v.height = drawn_.height;
    return true;
}

// Another size of the host's: the monitor's mode of that size, at the rate nearest to the host's, or else the first that is large enough
ScreenHost::Pick Mirror::wanted() {
    if (View v; !copying_ && look(v) && v.width && v.height) {
        uint32_t w = host_.own ? displayWidth_ : v.width, h = host_.own ? displayHeight_ : v.height;
        if (v.modeWidth) w = v.modeWidth, h = v.modeHeight;
        if (v.modeWidth && (v.width > w || v.height > h)) w = v.width, h = v.height; // the card's display engine only enlarges
        if (v.width != width_ || v.height != height_ || w != modeWidth_ || h != modeHeight_ || (v.rate && v.rate != rate_)) {
            width_ = v.width, height_ = v.height, modeWidth_ = w, modeHeight_ = h, serial_++;
            if (v.rate) rate_ = v.rate;
            any_ = false;
        }
    }
    uint32_t index = 0xffff;
    int64_t nearest = INT64_MAX;
    for (uint32_t i = 0; i < modes_.size(); i++) {
        const wf_mode &m = modes_[i];
        if (m.hdisplay != modeWidth_ || m.vdisplay != modeHeight_) continue;
        const int64_t off = rate_ ? std::abs(int64_t(m.clock) * 1000000 / (int64_t(m.htotal) * m.vtotal) - int64_t(rate_)) : 0;
        if (off < nearest) nearest = off, index = i;
    }
    for (uint32_t i = 0; i < modes_.size() && index == 0xffff; i++)
        if (modes_[i].hdisplay >= width_ && modes_[i].vdisplay >= height_) index = i;
    return {serial_, index, width_, height_};
}

void Mirror::point_at(ScreenHost::State &s, const View &v) const {
    s.x = v.x, s.y = v.y;
    if (displayWidth_ > v.width || displayHeight_ > v.height) { // enlarged there, with its shape kept
        const int64_t dw = displayWidth_, dh = displayHeight_, w = v.width, h = v.height;
        const int64_t wide = std::min(dw, w * dh / h), high = std::min(dh, h * dw / w);
        s.x = int32_t((v.x - (dw - wide) / 2) * w / wide);
        s.y = int32_t((v.y - (dh - high) / 2) * h / high);
    }
    s.pointer = pointer_ && v.pointer && s.x > -int32_t(WF_GLYPH_SIDE) && s.y > -int32_t(WF_GLYPH_SIDE) && s.x < int32_t(v.width) && s.y < int32_t(v.height);
}

ScreenHost::State Mirror::state(uint64_t glyph) {
    ScreenHost::State s{slot_, 0, 0, false};
    View v;
    if (!look(v)) return s;
    s.off = v.off;
    if (copying_ && c_->done()) {
        copying_ = false;
        if (next_ && !drawn_.runs) slot_ = next_;
        next_ = 0;
    }
    if (drawn_.slot && v.width == screen_->width() && v.height == screen_->height()) slot_ = drawn_.slot; // else after the mode change
    if (!v.picture && !drawn_.runs) slot_ = screen_->black(); // another display may copy into the last frame's buffer
    s.slot = slot_;
    point_at(s, v);
    if (copying_) return s;

    const uint64_t now = c_->now_us();
    const bool flipped = any_ && (v.picture != last_.picture || v.flips != last_.flips);
    flips_ |= flipped || v.swaps;
    // Only once the last picture is on the monitor: then the other two buffers are free
    const bool picture = v.picture && !drawn_.runs && taken_ == slot_ && v.width == width_ && v.height == height_ && v.width == screen_->width() && v.height == screen_->height() &&
                         (!any_ || flipped || now - pictureAt_ >= (flips_ ? kAgain : kInPlace));
    // New pointers may come at the same address, and near the edges the pointer moves inside its picture
    const bool shape = v.pointer != last_.pointer || v.pointerWidth != last_.pointerWidth || v.pointerHeight != last_.pointerHeight || v.pointerPitch != last_.pointerPitch;
    const bool pointer = shape || (v.pointer && (v.x != last_.x || v.y != last_.y || now - pointerAt_ >= kPointerAgain));
    if (!picture && !pointer) return s;

    bool any = picture;
    if (pointer) {
        const uint32_t w = std::min(v.pointerWidth, WF_GLYPH_SIDE), h = std::min(v.pointerHeight, WF_GLYPH_SIDE), row = WF_GLYPH_SIDE * 4;
        const uint64_t from = v.pointer && w && h && v.pointerPitch >= w * 4 ? c_->host(Copier::Host::Pointer, v.pointer, uint64_t(v.pointerPitch) * h) : 0;
        pointer_ = from != 0, any = any || from;
        if (from) { // put together behind the one that is shown: zeros, and the picture in their corner
            const uint64_t shown = c_->vram(glyph), zeros = shown + kGlyphBytes, whole = zeros + kGlyphBytes;
            c_->rows(zeros, row, whole, row, row, WF_GLYPH_SIDE);
            c_->rows(from, v.pointerPitch, whole, row, w * 4, h);
            c_->rows(whole, row, shown, row, row, WF_GLYPH_SIDE);
        }
        last_.pointer = v.pointer, last_.pointerWidth = v.pointerWidth, last_.pointerHeight = v.pointerHeight, last_.pointerPitch = v.pointerPitch;
        last_.x = v.x, last_.y = v.y;
        pointerAt_ = now;
    }
    if (picture) {
        const uint64_t from = v.pitch >= v.width * 4 ? c_->host(Copier::Host::Picture, v.picture, uint64_t(v.pitch) * v.height) : 0;
        if (!from) fail("the host's picture, %ux%u with 0x%x bytes a row, can't be copied", v.width, v.height, v.pitch);
        const uint32_t first = screen_->first_buffer();
        next_ = slot_ > first && slot_ <= first + Screen::kBuffers ? first + (slot_ - first) % Screen::kBuffers + 1 : first + 1;
        const uint64_t to = c_->vram((uint64_t(screen_->vram_mib()) << 20) + (next_ - 1) * screen_->buffer_bytes());
        c_->rows(from, v.pitch, to, screen_->pitch(), v.width * 4, v.height);
        last_.picture = v.picture, last_.flips = v.flips;
        any_ = true;
        pictureAt_ = now;
        copies_++;
    }
    if (!any) return s;
    c_->start();
    copying_ = true;
    return s;
}

} // namespace windfall::displays
