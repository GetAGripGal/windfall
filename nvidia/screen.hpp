// SPDX-License-Identifier: MIT
// The macOS desktop on a monitor on the card's HDMI or DisplayPort. The renderer copies each frame into one of three buffers in VRAM
// (MALUM_GPU_SCANOUT, renderer/metal/rwa/malum_gpud.c), the kernel says which one belongs to the framebuffer that WindowServer
// swapped in last and where the pointer is (WF_SEL_SCREEN), and this shows it. macOS offers the monitor's modes and picks one.
#pragma once
#include "display.hpp"
#include "windfall_abi.h"

#include <functional>

namespace windfall::nvidia {

struct ScreenHost { // the kernel; each throws Error if it doesn't answer
    struct Pick { uint32_t serial, index, width, height; }; // serial: changes with each; the size: of the frames
    struct State { uint32_t slot; int32_t x, y; bool pointer; }; // slot: + 1, 0 for none yet
    std::function<void(const wf_display &)> modes; // a monitor is there
    std::function<Pick()> wanted;
    std::function<void()> hold;            // a mode change begins
    std::function<void(uint32_t)> shown;   // and is over; the rate in mHz
    std::function<State(uint64_t)> state;  // the argument: where in VRAM the pointer's picture goes
    // A stock Mac (mac_screen.hpp), which draws a display of its own for the monitor: which of its modes to use, for good
    std::function<size_t(const std::vector<Mode> &)> choose;
    // Or none: always the frame that was swapped in. Otherwise the buffer to turn to from the one shown, or 0 (wf_ahead_next())
    std::function<uint32_t(uint32_t reads, uint32_t shown, uint32_t swapped)> next;
    std::function<void(uint32_t)> taken; // no buffer but this slot's is on the monitor any more
};

class Screen {
public:
    static constexpr uint32_t kBuffers = 3, kBufferMiB = 32; // or what the constructor is told
    static constexpr uint32_t kGlyphs = 3; // the pointer's picture, and room for mirror.cpp to make one
    enum Port { Hdmi, DisplayPort, Any }; // Any: the first with a monitor
    Screen(Compute &compute, Display &display, uint32_t bufferMiB = kBufferMiB, bool far = false, uint32_t buffers = kBuffers); // after Compute::start(), before share(); far: Compute::show_area()
    // Looks for a monitor, and shows black in a mode for the host's frames. False: there is none, or no mode fits
    bool begin(ScreenHost host, Port port = Hdmi);
    bool no_monitor() const { return !output_.id; } // begin() found none: it may be called again
    void tick(); // about once a millisecond
    uint32_t vram_mib() const { return uint32_t(buffers_ >> 20); } // where the renderer's buffers start
    uint64_t glyph() const { return glyph_; } // and the pointer's picture
    uint64_t buffer_bytes() const { return uint64_t(mib_) << 20; }
    uint32_t buffers() const { return count_; }
    uint32_t frames() const { return frames_; }
    uint32_t width() const { return width_; }
    uint32_t height() const { return height_; }
    uint32_t pitch() const; // in bytes
    const Monitor &monitor() const { return output_.monitor; }

private:
    Display::Picture picture(uint32_t slot) const;
    bool set(const Mode &mode);
    void take(const Display::Output &output); // and its modes
    const Display::Output *find(const std::vector<Display::Output> &outputs) const;
    void look_for_monitor(bool told); // told: by the firmware, that something changed on this port
    bool fits(uint32_t width, uint32_t height) const;

    Compute &c_;
    Display &d_;
    ScreenHost host_;
    Port port_ = Hdmi;
    Display::Output output_;
    std::vector<Mode> modes_;
    Mode now_{};
    uint32_t mib_, count_; // of each buffer, and how many
    uint64_t buffers_ = 0, glyph_ = 0;
    uint32_t width_ = 0, height_ = 0; // of the frames
    uint32_t before_ = 0; // the buffer that the monitor may still read while it turns to `shown_`
    uint32_t shown_ = 0, told_ = 0, served_ = 0, ticks_ = 0, frames_ = 0, changed_ = 0;
    bool offered_ = false, dark_ = false; // dark: DisplayPort's link doesn't train, tried again when the monitor answers; or no mode fits
    bool told_none_ = false;
    bool gone_ = false; // the monitor was pulled out: the next one may be another
    ScreenHost::State last_{};
};

} // namespace windfall::nvidia
