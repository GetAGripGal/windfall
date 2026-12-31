// SPDX-License-Identifier: MIT
// The host's second screen, which the CPU fills (the Altra's VGA: WF_CAP_VGA), while the card draws the desktop on several monitors:
// the card's copy engine writes each new frame of the first display to host memory, and the kernel shows it.
#pragma once
#include "mirror.hpp"

namespace windfall::displays {

class SecondScreen {
public:
    struct Host {
        std::function<Mirror::Drawn()> drawn; // the first display's newest frame
        std::function<void(uint32_t slots)> holds; // as ScreenHost's
        std::function<bool(uint64_t bytes, uint64_t &handle, uint64_t &bus)> allocate; // memory that the kernel can show
        std::function<void(uint64_t handle)> release;
        // held: the frame that the kernel may still read, or 0. Width 0: no more frames, and none is read afterwards
        std::function<bool(uint64_t handle, uint32_t width, uint32_t height, uint32_t pitch, uint64_t &held)> show;
    };
    static constexpr uint32_t kBuffers = 2; // to add to those of the card's monitors: the frame shown, and the one being copied

    SecondScreen(std::unique_ptr<Copier> copier, Host host) : c_(std::move(copier)), host_(std::move(host)) {}
    void tick(uint64_t pictures, uint64_t step); // as HostMonitors'
    void stop();                                 // throws nothing
    uint64_t copies() const { return copies_; }

private:
    static constexpr uint32_t kFrames = 3; // one being read, one just given, one to write
    bool resize(uint32_t width, uint32_t height);

    std::unique_ptr<Copier> c_;
    Host host_;
    uint32_t width_ = 0, height_ = 0, pitch_ = 0;
    uint64_t handle_ = 0, bus_ = 0, frame_ = 0, held_ = 0; // frame: bytes of each
    uint32_t newest_ = kFrames, next_ = 0;                 // of the frames
    uint32_t slot_ = 0, copied_ = 0, rest_ = 0;            // slots, from 1: being copied, and the last one that was
    bool copying_ = false, given_ = false, off_ = false;
    uint64_t copies_ = 0;
};

} // namespace windfall::displays
