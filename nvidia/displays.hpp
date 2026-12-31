// SPDX-License-Identifier: MIT
// The display engine and copy engine of an Nvidia card, for the desktop on several monitors (displays/).
#pragma once
#include "display.hpp"
#include "host_monitors.hpp"
#include "mac_screen.hpp" // copy_begin, copy_rows
#include "screens.hpp"

#include <cstring>
#include <functional>
#include <map>
#include <memory>

namespace windfall::nvidia {

using displays::HostMonitors, displays::Mirror, displays::Screen, displays::ScreenHost, displays::Screens;

class Heads final : public displays::Heads {
public:
    static_assert(kMost == Display::kHeads);
    explicit Heads(Display &display) : d_(display) {}
    std::vector<displays::Output> monitors(uint32_t leave) override {
        std::vector<displays::Output> all;
        for (const Display::Output &o : d_.outputs(leave)) {
            if (!o.connected || !o.monitorKnown) continue;
            displays::Output to{o.id, o.hdmi_port(), o.display_port(), o.name(), o.monitor, {}, {}};
            memcpy(to.edid, o.edid, sizeof to.edid);
            for (const Mode &m : o.monitor.modes)
                if (o.can_send(m)) to.modes.push_back(m);
            all.push_back(std::move(to));
            known_[o.id] = o;
        }
        return all;
    }
    bool connected(const displays::Output &o) override { return d_.connected(known_.at(o.id)); }
    bool same_monitor(const displays::Output &o) override { return d_.same_monitor(known_.at(o.id)); }
    uint32_t changed(uint32_t head) override { return d_.changed(head); }
    bool tells() const override { return d_.tells(); }
    void draw_black(const displays::Picture &p) override { d_.draw_black(ours(p)); }
    void show(const displays::Output &o, const Mode &m, const displays::Picture &p, uint32_t head) override { d_.show(known_.at(o.id), m, ours(p), head); }
    bool flip(const displays::Picture &p, uint32_t head) override { return d_.flip(ours(p), head); }
    bool settled(uint32_t head) override { return d_.settled(head); }
    void pointer_image(uint64_t vram, uint32_t head) override { d_.pointer_image(vram, head); }
    bool pointer(bool on, int32_t x, int32_t y, uint32_t head) override { return d_.pointer(on, x, y, head); }
    void hide(uint32_t head) override { d_.hide(head); }
    void standby(const displays::Output &o) override { d_.standby(known_.at(o.id)); }
    bool sound(uint32_t head) const override { return d_.sound(head); }
    bool lost(const displays::Output &o) override { return d_.lost(known_.at(o.id)); }
    DpLink link(uint32_t head) const override { return d_.link(head); }

private:
    static Display::Picture ours(const displays::Picture &p) { return {p.vram, p.width, p.height, p.pitch}; }
    Display &d_;
    std::map<uint32_t, Display::Output> known_; // by id, as monitors() last found it
};

// The kernel's channel for this program's commands, after Compute::share()
struct Channel {
    std::function<uint64_t(uint64_t)> push; // one entry for the ring (wf_nv_entry); its number
    std::function<bool(uint64_t)> done;     // whether that one has run
};

class Copier final : public displays::Copier {
public:
    // After Compute::start(), before share(). writes: host() is for a Target
    Copier(Compute &compute, Bus &bus, Channel channel, bool writes = false) : c_(compute), bus_(bus), channel_(std::move(channel)), commands_(c_.host_buffer(kPage)), pictures_(writes ? 2 : 4), pointers_(writes ? 0 : 4) {
        for (Range &r : pictures_) r.address = c_.range(kMostPicture);
        for (Range &r : pointers_) r.address = c_.range(kMostPointer);
    }
    uint64_t vram(uint64_t offset) const override { return Compute::kVramBase + offset; }
    uint64_t host(Host what, uint64_t bus, uint64_t size) override {
        std::vector<Range> &ranges = what == Host::Pointer ? pointers_ : pictures_;
        const uint64_t from = bus & ~(kPage - 1), end = (bus + size + kPage - 1) & ~(kPage - 1);
        if (!bus || !size || end - from > (what == Host::Pointer ? kMostPointer : kMostPicture)) return 0;
        Range *oldest = &ranges.at(0);
        for (Range &r : ranges) {
            if (r.from == from && r.size >= end - from) {
                r.used = ++uses_;
                return r.address + (bus - from);
            }
            if (r.used < oldest->used) oldest = &r;
        }
        c_.point(oldest->address, from, end - from, oldest->size, what == Host::Target);
        oldest->from = from, oldest->size = end - from, oldest->used = ++uses_;
        return oldest->address + (bus - from);
    }
    void rows(uint64_t from, uint32_t fromPitch, uint64_t to, uint32_t toPitch, uint32_t bytes, uint32_t count) override {
        auto *const commands = reinterpret_cast<uint32_t *>(commands_.host.cpu);
        if (!dwords_) dwords_ = copy_begin(commands, c_.copy_class());
        dwords_ += copy_rows(commands + dwords_, from, fromPitch, to, toPitch, bytes, count);
    }
    void start() override {
        bus_.sync(commands_.host.cpu, dwords_ * 4);
        sequence_ = channel_.push(wf_nv_entry(commands_.address, std::exchange(dwords_, 0)));
    }
    bool done() override {
        if (sequence_ && channel_.done(sequence_)) sequence_ = 0;
        return !sequence_;
    }
    uint64_t now_us() override { return bus_.now_us(); }

private:
    static constexpr uint64_t kPage = 4096;
    struct Range { // framebuffers that stay mapped
        uint64_t address = 0, from = 0, size = 0, used = 0;
    };
    Compute &c_;
    Bus &bus_;
    Channel channel_;
    Compute::Buffer commands_;
    std::vector<Range> pictures_, pointers_;
    uint64_t uses_ = 0, sequence_ = 0;
    uint32_t dwords_ = 0;
};

// far: Compute::show_area()
inline displays::Allocate show_area(Compute &c, bool far) {
    return [&c, far](uint64_t pictures, uint64_t glyphs) {
        const auto area = c.show_area(pictures, glyphs, far);
        return displays::Area{area.pictures, area.rest};
    };
}

} // namespace windfall::nvidia
