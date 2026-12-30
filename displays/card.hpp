// SPDX-License-Identifier: MIT
// What the desktop on several monitors (screens.hpp, mirror.hpp, host_monitors.hpp) needs of a card: its display engine and its
// copy engine. nvidia/displays.hpp and amdgpu/displays.cpp have them. Each call throws std::runtime_error if the card fails.
#pragma once
#include "dp_link.hpp"
#include "modes.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace windfall::displays {

[[noreturn]] void fail(const char *format, ...) __attribute__((format(printf, 1, 2)));

struct Output { // of the card, with a monitor
    uint32_t id = 0; // one bit
    bool hdmi = false, displayPort = false; // the connector is HDMI; DisplayPort is sent, not to an adapter from it to HDMI
    std::string name; // of the connector
    Monitor monitor;
    uint8_t edid[128] = {}; // its first block
    std::vector<Mode> modes; // the monitor's that the card can send
};

struct Picture { // rows of 32-bit pixels (blue in the lowest byte), in VRAM
    uint64_t vram = 0;
    uint32_t width = 0, height = 0, pitch = 0;
};

class Heads { // each sends one picture to one monitor
public:
    static constexpr uint32_t kMost = 4;
    virtual ~Heads() = default;
    virtual std::vector<Output> monitors(uint32_t leave) = 0; // looks anew each time, but not at the outputs in `leave`
    virtual bool connected(const Output &output) = 0;    // now; doesn't read its EDID
    virtual bool same_monitor(const Output &output) = 0; // as when monitors() read it; leaves the link alone
    virtual uint32_t changed(uint32_t head) = 0; // the outputs whose monitor came, went or asked for attention since this head's last call, if
    virtual bool tells() const = 0;              // the card tells of them
    virtual void draw_black(const Picture &picture) = 0;
    virtual void show(const Output &output, const Mode &mode, const Picture &picture, uint32_t head) = 0; // a smaller picture fills the screen too
    // Shows another picture of the same size from the next frame on. False: the last one still waits for its frame
    virtual bool flip(const Picture &picture, uint32_t head) = 0;
    virtual bool settled(uint32_t head) = 0; // the last flip's picture is on the monitor, and the one before isn't any more
    // The pointer: 128x128 premultiplied pixels, for every show() from now on, which begins with it hidden
    virtual void pointer_image(uint64_t vram, uint32_t head) = 0;
    virtual bool pointer(bool on, int32_t x, int32_t y, uint32_t head) = 0; // its top left corner, in the picture's pixels. False: not now
    virtual void hide(uint32_t head) = 0;
    virtual void standby(const Output &output) = 0; // after hide(). show() wakes the monitor
    virtual bool sound(uint32_t head) const = 0; // the monitor plays sound
    virtual bool lost(const Output &output) = 0; // a DisplayPort monitor is there, but receives no link. show() brings it back
    virtual DpLink link(uint32_t head) const = 0; // DisplayPort's, while a picture is on; otherwise 0 lanes
};

class Copier { // the card's copy engine, for one user with one piece of work at a time
public:
    enum class Host { Picture, Pointer, Target }; // what of the host's memory: the last is written
    static constexpr uint64_t kMostPicture = 36 << 20, kMostPointer = 2 << 20;
    virtual ~Copier() = default;
    virtual uint64_t vram(uint64_t offset) const = 0; // addresses for rows()
    virtual uint64_t host(Host what, uint64_t bus, uint64_t size) = 0; // only while nothing runs. 0: too large
    virtual void rows(uint64_t from, uint32_t fromPitch, uint64_t to, uint32_t toPitch, uint32_t bytes, uint32_t count) = 0; // in this order
    virtual void start() = 0; // what rows() collected
    virtual bool done() = 0;  // nothing runs
    virtual uint64_t now_us() = 0;
};

struct Area { uint64_t pictures = 0, glyphs = 0; }; // in VRAM
using Allocate = std::function<Area(uint64_t pictures, uint64_t glyphs)>; // so many bytes of each, the glyphs zero at first

} // namespace windfall::displays
