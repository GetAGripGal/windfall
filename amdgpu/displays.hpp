// SPDX-License-Identifier: MIT
// The copy engine for the desktop on several monitors (displays/): the graphics ring's CP DMA, on GFX8 and GFX10 to GFX12, whose command
// buffers run without a page table. It reads the host's framebuffers where they are, and writes finished frames there.
#pragma once
#include "card.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <vector>

namespace windfall::amdgpu {

struct CopyRing {
    uint64_t fbMc = 0;  // VRAM's GPU address
    uint32_t most = 0;  // bytes for one packet
    std::function<uint32_t(const uint32_t *commands, uint32_t dwords, uint32_t place)> submit; // place: whose command buffer. Its fence, 0: refused
    std::function<bool(uint32_t fence)> done;
    std::function<uint64_t()> now_us;
    bool l2 = true;     // through the L2 cache, which submissions invalidate and write back; on Polaris straight to memory
    uint64_t hostFrom = 0, hostTo = ~uint64_t(0); // the host's RAM that the card reaches: on the Pi all of it. Other addresses would stop the card
};
constexpr uint32_t kCopyDwords = 32768; // room for a 4K picture whose rows go one by one
constexpr uint32_t most_copy(bool gfx11) { return gfx11 ? (32u << 10) - 64 : 1u << 20; } // Mesa's si_cp_dma.c: GFX11 and later take less than 32 KiB

class CopyCommands {
public:
    explicit CopyCommands(const CopyRing &ring) : ring_(ring) {}
    void copy(uint64_t from, uint64_t to, uint64_t bytes) {
        for (uint64_t n; bytes; bytes -= n, from += n, to += n) add(3, from, to, uint32_t(n = std::min<uint64_t>(bytes, ring_.most)));
    }
    void fill(uint32_t value, uint64_t to, uint64_t bytes) { // SRC_SEL 2: the source address is the value
        for (uint64_t n; bytes; bytes -= n, to += n) add(2, value, to, uint32_t(n = std::min<uint64_t>(bytes, ring_.most)));
    }
    void barrier() { // what comes next waits for the last packet: CP_SYNC
        if (last_ != kNone) c_[last_ + 1] |= 1u << 31;
    }
    uint32_t submit(uint32_t place) {
        barrier();
        while (c_.size() % 8) c_.push_back(0xffff1000); // a NOP of one dword
        const uint32_t fence = ring_.submit(c_.data(), uint32_t(c_.size()), place);
        c_.clear(), last_ = kNone;
        if (!fence) displays::fail("the kernel doesn't take the copies");
        return fence;
    }

private:
    static constexpr size_t kNone = ~size_t(0);
    void add(uint32_t source, uint64_t from, uint64_t to, uint32_t bytes) { // DMA_DATA, ENGINE ME
        if (c_.size() + 7 + 8 > kCopyDwords) displays::fail("too many rows for one copy");
        last_ = c_.size();
        const uint32_t memory = ring_.l2 ? 3 : 0;
        c_.insert(c_.end(), {3u << 30 | 5u << 16 | 0x50u << 8, memory << 20 | (source == 3 ? memory : source) << 29, uint32_t(from), uint32_t(from >> 32), uint32_t(to), uint32_t(to >> 32), bytes});
    }
    const CopyRing &ring_;
    std::vector<uint32_t> c_;
    size_t last_ = kNone;
};

class Copier final : public displays::Copier {
public:
    Copier(const CopyRing &ring, uint32_t place) : ring_(ring), commands_(ring), place_(place) {}
    uint64_t vram(uint64_t offset) const override { return ring_.fbMc + offset; }
    uint64_t host(Host what, uint64_t bus, uint64_t size) override {
        if (bus < ring_.hostFrom || size > ring_.hostTo - ring_.hostFrom || bus - ring_.hostFrom > ring_.hostTo - ring_.hostFrom - size) return 0;
        return bus && size && size <= (what == Host::Pointer ? kMostPointer : kMostPicture) ? bus : 0;
    }
    void rows(uint64_t from, uint32_t fromPitch, uint64_t to, uint32_t toPitch, uint32_t bytes, uint32_t count) override {
        if (fromPitch == toPitch && bytes == toPitch) commands_.copy(from, to, uint64_t(bytes) * count);
        else for (uint32_t i = 0; i < count; ++i) commands_.copy(from + uint64_t(i) * fromPitch, to + uint64_t(i) * toPitch, bytes);
        commands_.barrier();
    }
    void start() override { fence_ = commands_.submit(place_); }
    bool done() override {
        if (fence_ && ring_.done(fence_)) fence_ = 0;
        return !fence_;
    }
    uint64_t now_us() override { return ring_.now_us(); }

private:
    const CopyRing &ring_;
    CopyCommands commands_;
    const uint32_t place_;
    uint32_t fence_ = 0;
};

} // namespace windfall::amdgpu
