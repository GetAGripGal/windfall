// SPDX-License-Identifier: MIT
// dce11_screen.hpp against a made-up Polaris display engine, whose surface address changes at the vertical blank only, and the
// modes that `modeset --mode` finds. ci/dce11_sim.sh builds and runs it.
#include "dce11_screen.hpp"
#include "modes.hpp"

#include <map>

using namespace windfall::dce11;

namespace {

constexpr uint64_t kFb = 0xf400000000ull, kHome = kFb + kModesetSurface;

struct Engine {
    std::map<uint32_t, uint32_t> reg;
    uint64_t shown[6] = {}, next[6] = {};
    bool cursorLocked[6] = {}, torn = false; // torn: the cursor changed without its lock

    static int crtc(uint32_t r, uint32_t base) {
        for (int i = 0; i < 6; ++i)
            if (r == base + kCrtcOffset[i]) return i;
        return -1;
    }
    uint32_t rd(uint32_t r) {
        const int i = crtc(r, mmGRPH_UPDATE);
        return i >= 0 ? (shown[i] != next[i] ? kSurfacePending : 0u) : reg[r];
    }
    void wr(uint32_t r, uint32_t v) {
        reg[r] = v;
        if (const int i = crtc(r, mmGRPH_PRIMARY_SURFACE_ADDRESS); i >= 0)
            next[i] = uint64_t(reg[mmGRPH_PRIMARY_SURFACE_ADDRESS_HIGH + kCrtcOffset[i]]) << 32 | v;
        if (const int i = crtc(r, mmCUR_UPDATE); i >= 0) cursorLocked[i] = v >> 16 & 1;
        for (const uint32_t c : {mmCUR_CONTROL, mmCUR_SURFACE_ADDRESS, mmCUR_SURFACE_ADDRESS_HIGH, mmCUR_SIZE, mmCUR_POSITION, mmCUR_HOT_SPOT})
            if (const int i = crtc(r, c); i >= 0) torn |= !cursorLocked[i];
    }
    void vblank() {
        for (int i = 0; i < 6; ++i) shown[i] = next[i];
    }
    void picture(int i, uint32_t w, uint32_t h, uint64_t mc) { // what modeset leaves
        const uint32_t o = kCrtcOffset[i];
        reg[mmCRTC_CONTROL + o] = reg[mmGRPH_ENABLE + o] = 1;
        reg[mmGRPH_X_END + o] = w, reg[mmGRPH_Y_END + o] = h, reg[mmGRPH_PITCH + o] = (w + 63) & ~63u;
        wr(mmGRPH_PRIMARY_SURFACE_ADDRESS_HIGH + o, uint32_t(mc >> 32)), wr(mmGRPH_PRIMARY_SURFACE_ADDRESS + o, uint32_t(mc));
        shown[i] = next[i];
    }
};
uint32_t bus_rd(void *c, uint32_t r) { return static_cast<Engine *>(c)->rd(r); }
void bus_wr(void *c, uint32_t r, uint32_t v) { static_cast<Engine *>(c)->wr(r, v); }

unsigned g_failed = 0;
void check(bool ok, const char *what) {
    printf("%s: %s\n", ok ? "ok" : "FAILED", what);
    g_failed += !ok;
}

} // namespace

int main() {
    using windfall::amdgpu::Gfx10Screen;
    constexpr uint64_t kBar = 256u << 20;
    Engine e;
    e.reg[mmMC_VM_FB_LOCATION] = 0xf4fff400;
    const windfall::amdgpu::Bus bus{&e, bus_rd, bus_wr, nullptr, kBar, 0x67df, 0xe7};
    const Registers regs{bus};
    const windfall::amdgpu::ScreenCalls &calls = kScreenCalls;
    Gfx10Screen s;
    check(!screen(regs, kBar, s), "no picture before modeset");
    e.picture(0, 1366, 768, kHome);
    check(screen(regs, kBar, s) && s.width == 1366 && s.height == 768 && s.pitch == 1408 && s.modeWidth == 1366 && s.modeHeight == 768 &&
              s.home == kHome && s.shown == kHome, "the picture that modeset put up");
    check(!screen(regs, 18u << 20, s), "not one that the CPU can't reach");

    // Two more CRTCs with the same surface, one of them at another size, and one with its own
    const uint64_t other = kFb + (300ull << 20);
    e.picture(0, 1920, 1080, kHome), e.picture(1, 1920, 1080, kHome), e.picture(3, 1280, 720, kHome), e.picture(4, 1920, 1080, other + 4096);
    find_clones(regs);
    check(g_crtcs == std::vector<uint32_t>{0, 0x200}, "the CRTC that shows the same");
    check(!calls.flip_pending(bus, s), "no flip is under way at first");
    calls.flip(bus, s, other);
    check(calls.flip_pending(bus, s) && e.shown[0] == kHome, "a flip waits for the vertical blank");
    e.vblank();
    check(!calls.flip_pending(bus, s) && e.shown[0] == other && e.shown[1] == other && e.shown[3] == kHome && e.shown[4] == other + 4096,
          "and is taken by the CRTC and its clone alone");
    check(screen(regs, kBar, s) && s.home == kHome && s.shown == other, "a desktop that was killed: home is still modeset's surface");

    calls.cursor(bus, s, other, -5, 600);
    check(e.reg[mmCUR_CONTROL] == 0x201 && e.reg[mmCUR_CONTROL + 0x200] == 0x201 && e.reg[mmCUR_SURFACE_ADDRESS] == uint32_t(other) &&
              e.reg[mmCUR_SURFACE_ADDRESS_HIGH] == uint32_t(other >> 32) && e.reg[mmCUR_SIZE] == (127u << 16 | 127) &&
              e.reg[mmCUR_POSITION] == 600 && e.reg[mmCUR_HOT_SPOT] == 5u << 16, "the cursor, partly past the left edge");
    calls.cursor(bus, s, other, 30, -4000);
    check(e.reg[mmCUR_POSITION] == 30u << 16 && e.reg[mmCUR_HOT_SPOT] == 127, "and far past the top");
    calls.cursor(bus, s, 0, 0, 0);
    check(!(e.reg[mmCUR_CONTROL] & 1) && !(e.reg[mmCUR_CONTROL + 0x200] & 1) && !e.cursorLocked[0] && !e.torn, "and gone, each change under its lock");

    // `displays`: each CRTC shows a picture of its own
    e.picture(0, 1920, 1080, kHome), e.picture(1, 1280, 720, other);
    flip(regs, other + 8192, {kCrtcOffset[1]});
    check(flip_pending(regs, kCrtcOffset[1]) && !flip_pending(regs), "a flip on one CRTC alone");
    e.vblank();
    check(e.shown[0] == kHome && e.shown[1] == other + 8192 && !flip_pending(regs, kCrtcOffset[1]), "leaves the other's picture");
    cursor(regs, other, 128, 128, 7, 8, {kCrtcOffset[1]});
    check(!(e.reg[mmCUR_CONTROL] & 1) && e.reg[mmCUR_CONTROL + 0x200] == 0x201 && e.reg[mmCUR_POSITION + 0x200] == (7u << 16 | 8) && !e.torn, "and the cursor too");

    const windfall::Mode *p60 = windfall::cta_mode(4), *p50 = windfall::cta_mode(19), *full = windfall::cta_mode(16);
    windfall::Mode m = *full;
    const std::vector<windfall::Mode> modes{*p50, *full, *p60};
    check(windfall::find_mode(modes, 1280, 720, 0, m) && m.htotal == p60->htotal, "a size without a rate: the fastest");
    check(windfall::find_mode(modes, 1280, 720, 50, m) && m.htotal == p50->htotal, "a size with its rate");
    check(!windfall::find_mode(modes, 1280, 720, 75, m) && m.htotal == p50->htotal, "a rate that the monitor doesn't list");
    if (g_failed) printf("%u checks FAILED\n", g_failed);
    return g_failed ? 1 : 0;
}
