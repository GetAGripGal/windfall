// SPDX-License-Identifier: MIT
// macOS's displays on a card's monitors, on a host that has one for each of several monitors (WF_CAP_DISPLAYS: the Pi 5, the Altra). The host's
// GPU or the card draws them; the monitors on the host's own ports get the card's frames too, and so does the Altra's VGA. windfall-nvidia's `serve` and
// windfall-amdgpu's `displays` run it.
#pragma once
#include "host_monitors.hpp"
#include "mirror.hpp"
#include "screens.hpp"
#include "second_screen.hpp"
#include "windfall_desktop.h"

#include <functional>
#include <memory>
#include <vector>

namespace windfall::displays {

class Kernel { // windfall_abi.h's SCANOUT and DISPLAY; kernel_host.hpp has it
public:
    virtual ~Kernel() = default;
    virtual uint32_t scanout(uint64_t out[8], int display) = 0; // how many came, 0: none. display: -1 on a host with only one
    virtual HostMonitors::Answer target(uint32_t display, uint64_t out[5]) = 0;
    virtual bool flip(uint32_t display, uint32_t index) = 0;
    virtual void display(uint64_t what, uint64_t argument, const wf_display *monitor, uint64_t out[2]) = 0; // throws std::runtime_error
};

// What the renderer has to know, before and after there is a file for it
struct Frames {
    static constexpr uint32_t kHostPorts = 2; // at most
    static_assert(WF_DESKTOP_DISPLAYS == WF_DISPLAYS + kHostPorts && WF_DESKTOP_BUFFERS >= WF_DISPLAYS * Screens::kBuffers + kHostPorts * HostMonitors::kBuffers);
    wf_desktop *file = nullptr; // from the renderer, when the card draws the desktop
    uint32_t shown[WF_DESKTOP_DISPLAYS] = {};
    void open(uint32_t vramMib, uint32_t stepMib, uint32_t buffers);
    void close(); // the renderer leaves the buffers alone from its next frame on
    void hold(uint32_t display, uint32_t slots);
    Mirror::Drawn drawn(uint32_t surface) const;
    int follows(int display) const; // which of the host's displays that one mirrors, or -1
};

// display: which one of the host's, where there may be several; or -1. place: which one here, from 0
std::unique_ptr<Mirror> make_mirror(std::unique_ptr<Copier> copier, Kernel &kernel, uint64_t caps, const Mode &size, Frames &all, int display = -1, uint32_t place = 0, bool own = false);

class Desktop {
public:
    using Copiers = std::function<std::unique_ptr<Copier>(bool writes)>; // writes: for a Target
    // drawn: the card draws the desktop. size: for it, or 0
    Desktop(Heads &heads, const Allocate &allocate, Kernel &kernel, uint64_t caps, bool drawn, const Mode &size = {});
    ~Desktop();
    // before the first tick(). second: for a host with WF_CAP_VGA, its allocate, release and show
    void open(const Copiers &make, const SecondScreen::Host *second = nullptr);
    void tick();                    // about once a millisecond
    void end();                     // what was shown, in the log. The heads stay as they are
    uint32_t lit() const { return screens_->lit(); }

private:
    Kernel &kernel_;
    const uint64_t caps_;
    const Mode size_;
    // The host's displays that can each have a monitor: those only for the card, if it draws the desktop and there are any, or
    // else those with a picture in RAM. On a host without such ones, all: the card has to draw them
    uint32_t first_ = 0, count_ = 1;
    bool own_ = false; // only the card has their pictures
    Frames frames_;
    std::vector<std::unique_ptr<Mirror>> mirrors_;
    std::unique_ptr<Screens> screens_;
    std::unique_ptr<HostMonitors> hostMonitors_; // which the card copies its frames to
    std::unique_ptr<SecondScreen> second_;
    uint32_t ticks_ = 0;
    bool tried_ = false;
};

} // namespace windfall::displays
