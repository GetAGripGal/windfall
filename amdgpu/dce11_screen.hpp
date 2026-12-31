// SPDX-License-Identifier: MIT
#pragma once
// The picture `modeset` put up on a Polaris card (DCE 11.2), for whoever shows frames in it: where it is, flips at the vertical blank
// and the hardware cursor. The Pi's mirror and the desktop on a stock Mac use it. After dce_v11_0.c (dce_v11_0_page_flip and
// the cursor functions); offsets from dce_11_2_d.h, in dwords, for CRTC 0. Card: rd(reg) and wr(reg, value).
#include "gfx10.hpp"

#include <algorithm>
#include <cstdio>
#include <vector>

namespace windfall::dce11 {

constexpr uint32_t kCrtcOffset[6] = {0x0, 0x200, 0x400, 0x2600, 0x2800, 0x2a00}; // add for CRTC n (vid.h CRTCn_REGISTER_OFFSET)
enum : uint32_t {
    mmMC_VM_FB_LOCATION = 0x809,
    mmGRPH_ENABLE = 0x1a00,
    mmGRPH_PRIMARY_SURFACE_ADDRESS = 0x1a04,
    mmGRPH_PITCH = 0x1a06,
    mmGRPH_PRIMARY_SURFACE_ADDRESS_HIGH = 0x1a07,
    mmGRPH_X_END = 0x1a0d,
    mmGRPH_Y_END = 0x1a0e,
    mmGRPH_UPDATE = 0x1a11,
    mmCUR_CONTROL = 0x1a66, // the image's rows are 128 pixels apart
    mmCUR_SURFACE_ADDRESS = 0x1a67,
    mmCUR_SIZE = 0x1a68,
    mmCUR_SURFACE_ADDRESS_HIGH = 0x1a69,
    mmCUR_POSITION = 0x1a6a,
    mmCUR_HOT_SPOT = 0x1a6b,
    mmCUR_UPDATE = 0x1a6e,
    mmCRTC_CONTROL = 0x1b9c,
};
constexpr uint32_t kSurfacePending = 0x4;    // in GRPH_UPDATE: GRPH_SURFACE_UPDATE_PENDING stays set until the flip is taken
constexpr uint64_t kModesetSurface = 16u << 20; // into VRAM

template <class Card> uint64_t fb_base(const Card &c) { return uint64_t(c.rd(mmMC_VM_FB_LOCATION) & 0xffff) << 24; }

// Register offsets of the CRTCs that show CRTC 0's surface (modeset --crtc N clones); CRTC 0 first.
inline std::vector<uint32_t> g_crtcs = {0};
template <class Card> void find_clones(const Card &c) {
    g_crtcs = {0};
    const uint32_t addr = c.rd(mmGRPH_PRIMARY_SURFACE_ADDRESS), hi = c.rd(mmGRPH_PRIMARY_SURFACE_ADDRESS_HIGH);
    for (uint8_t n = 1; n < 6; ++n) {
        const uint32_t o = kCrtcOffset[n];
        if (!(c.rd(mmCRTC_CONTROL + o) & 1) || !(c.rd(mmGRPH_ENABLE + o) & 1)) continue;
        if (c.rd(mmGRPH_PRIMARY_SURFACE_ADDRESS + o) != addr || c.rd(mmGRPH_PRIMARY_SURFACE_ADDRESS_HIGH + o) != hi)
            continue;
        if (c.rd(mmGRPH_X_END + o) != c.rd(mmGRPH_X_END) || c.rd(mmGRPH_Y_END + o) != c.rd(mmGRPH_Y_END) ||
            c.rd(mmGRPH_PITCH + o) != c.rd(mmGRPH_PITCH)) {
            printf("  CRTC%u shows the surface at another size: not mirrored to it\n", n);
            continue;
        }
        g_crtcs.push_back(o);
        printf("  CRTC%u shows the same surface: mirrored to it too\n", n);
    }
}

// At the next vertical blank (modeset leaves GRPH_FLIP_CONTROL's H_RETRACE_EN 0). The low half posts both; the read pushes it out.
template <class Card> void flip(const Card &c, uint64_t mc, const std::vector<uint32_t> &crtcs = g_crtcs) {
    for (const uint32_t o : crtcs) {
        c.wr(mmGRPH_PRIMARY_SURFACE_ADDRESS_HIGH + o, uint32_t(mc >> 32));
        c.wr(mmGRPH_PRIMARY_SURFACE_ADDRESS + o, uint32_t(mc));
    }
    (void)c.rd(mmGRPH_PRIMARY_SURFACE_ADDRESS);
}
template <class Card> bool flip_pending(const Card &c, uint32_t o = 0) { return c.rd(mmGRPH_UPDATE + o) & kSurfacePending; }

// w x h premultiplied BGRA pixels at mc, 128 to a row, their corner at x, y (may be negative); mc 0 hides the cursor.
template <class Card> void cursor(const Card &c, uint64_t mc, uint32_t w, uint32_t h, int32_t x, int32_t y,
                                   const std::vector<uint32_t> &crtcs = g_crtcs) {
    const auto wr = [&](uint32_t reg, uint32_t v) {
        for (const uint32_t o : crtcs) c.wr(reg + o, v);
    };
    wr(mmCUR_UPDATE, 0x10000); // CURSOR_UPDATE_LOCK: the changes below land together
    if (mc) {
        // The position is unsigned: a cursor past the left or top edge moves its hot spot instead
        const uint32_t hx = uint32_t(std::clamp(-x, 0, int32_t(w) - 1)), hy = uint32_t(std::clamp(-y, 0, int32_t(h) - 1));
        wr(mmCUR_SURFACE_ADDRESS_HIGH, uint32_t(mc >> 32));
        wr(mmCUR_SURFACE_ADDRESS, uint32_t(mc));
        wr(mmCUR_SIZE, (w - 1) << 16 | (h - 1));
        wr(mmCUR_HOT_SPOT, hx << 16 | hy);
        wr(mmCUR_POSITION, uint32_t(std::max(x, 0)) << 16 | uint32_t(std::max(y, 0)));
        wr(mmCUR_CONTROL, 1u | 2u << 8); // CURSOR_EN, 32-bit premultiplied alpha
    } else {
        wr(mmCUR_CONTROL, 0);
    }
    wr(mmCUR_UPDATE, 0);
}

// What CRTC 0 shows. False without a picture that a program can copy into.
template <class Card> bool screen(const Card &c, uint64_t vramSize, amdgpu::Gfx10Screen &out) {
    out = {};
    out.width = out.modeWidth = c.rd(mmGRPH_X_END), out.height = out.modeHeight = c.rd(mmGRPH_Y_END); // nothing enlarges it
    out.pitch = c.rd(mmGRPH_PITCH);
    out.home = fb_base(c) + kModesetSurface;
    out.shown = uint64_t(c.rd(mmGRPH_PRIMARY_SURFACE_ADDRESS_HIGH)) << 32 | c.rd(mmGRPH_PRIMARY_SURFACE_ADDRESS);
    if (!(c.rd(mmCRTC_CONTROL) & 1) || !(c.rd(mmGRPH_ENABLE) & 1) || !out.width || !out.height || out.pitch < out.width)
        return printf("The card shows no picture: run 'modeset' first\n"), false;
    if (kModesetSurface + uint64_t(out.pitch) * out.height * 4 > vramSize)
        return printf("The CPU doesn't reach all of the card's %ux%u picture\n", out.width, out.height), false;
    return true;
}

// The same for desktop's code, which knows the card as a Bus
struct Registers {
    const amdgpu::Bus &bus;
    uint32_t rd(uint32_t reg) const { return bus.rd(bus.cookie, reg); }
    void wr(uint32_t reg, uint32_t v) const { bus.wr(bus.cookie, reg, v); }
};
inline const amdgpu::ScreenCalls kScreenCalls = {
    [](const amdgpu::Bus &, amdgpu::Gfx10Screen &, uint32_t, uint32_t) { return false; }, // modeset leaves the scaler off
    [](const amdgpu::Bus &bus, const amdgpu::Gfx10Screen &, uint64_t mc) { flip(Registers{bus}, mc); },
    [](const amdgpu::Bus &bus, const amdgpu::Gfx10Screen &) { return flip_pending(Registers{bus}); },
    [](const amdgpu::Bus &bus, const amdgpu::Gfx10Screen &, uint64_t mc, int32_t x, int32_t y) {
        cursor(Registers{bus}, mc, amdgpu::kGfx10CursorSide, amdgpu::kGfx10CursorSide, x, y);
    },
    nullptr, // only the mirror asks for the pin, with registers of its own
};

} // namespace windfall::dce11
