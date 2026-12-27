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
};

class Screen {
public:
    static constexpr uint32_t kBuffers = 3, kBufferMiB = 32;
    enum Port { Hdmi, DisplayPort, Any }; // Any: the first with a monitor
    Screen(Compute &compute, Display &display); // after Compute::start(), before share()
    // Looks for a monitor, and shows black in a mode for the host's frames. False: there is none, or no mode fits
    bool begin(ScreenHost host, Port port = Hdmi);
    void tick(); // about once a millisecond
    uint32_t vram_mib() const { return uint32_t(buffers_ >> 20); } // where the renderer's buffers start
    uint32_t frames() const { return frames_; }

private:
    Display::Picture picture(uint32_t slot) const;
    bool set(const Mode &mode);

    Compute &c_;
    Display &d_;
    ScreenHost host_;
    Display::Output output_;
    std::vector<Mode> modes_;
    Mode now_{};
    uint64_t buffers_ = 0, glyph_ = 0;
    uint32_t width_ = 0, height_ = 0; // of the frames
    uint32_t shown_ = 0, served_ = 0, ticks_ = 0, frames_ = 0;
    bool offered_ = false, dark_ = false; // dark: DisplayPort's link doesn't train; tried again when the monitor answers
    ScreenHost::State last_{};
};

} // namespace windfall::nvidia
