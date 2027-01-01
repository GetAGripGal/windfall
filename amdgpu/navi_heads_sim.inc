// SPDX-License-Identifier: MIT
// Two monitors on a simulated Navi card, for gfx10_sim.cpp and navi_display_sim.inc. Card has the DisplayPort monitor on
// HPD1 and link kLink, connector 0, and the HDMI one on kHdmiLink, connector 1.
// Both at once, as displays/screen.cpp uses them.
bool check_heads(Card &c, const windfall::amdgpu::Bus &bus, const char *dir, const windfall::amdgpu::Gfx10Vbios &vbios) {
    using namespace windfall::amdgpu;
    const auto fail = [](const char *what) { return printf("SIM: two monitors: %s\n", what), false; };
#define EACH(block, name, i) (REG(DMU, block##0_##name) + (i) * (REG(DMU, block##1_##name) - REG(DMU, block##0_##name)))
    const auto runs = [&](uint32_t pipe) { return c.reg[EACH(OTG, OTG_CONTROL, pipe)] >> 16 & 1; };
#if DCN32
    constexpr uint32_t whole = DCN41 ? 0x14 : 0x12;
    // Whether these pipes, and no others, have equal parts of the buffer
    const auto shared = [&](uint32_t pipes) {
        for (uint32_t i = 0; i < 4; ++i)
            if ((c.reg[EACH(DCHUBBUB_DET, CTRL, i)] & 0x1f) != (pipes >> i & 1 ? whole / uint32_t(std::popcount(pipes)) : 0)) return false;
        return true;
    };
    const auto memory_held = [&] { return c.held[PPCLK_UCLK] > 96; };
#else
    const auto shared = [&](uint32_t pipes) { return c.displays == uint32_t(std::popcount(pipes)); }; // the SMU knows how many
    const auto memory_held = [&] { return c.memory == 1000; };
#endif
    const auto front = [&](uint32_t pipe, uint32_t link) { return DCN41 ? link : pipe; };
    const auto own_timing = [&](uint32_t pipe) { return (c.reg[EACH(HUBP, DCHUBP_CNTL, pipe)] >> 4 & 0xf) == pipe; }; // HUBP_VTG_SEL
#if !DCN32 && GFX10_1 // DCN 2.0
    const auto own_lock = [&](uint32_t pipe) { return (c.reg[EACH(OTG, OTG_GLOBAL_CONTROL0, pipe)] >> 25 & 7) == pipe; };
#else
    const auto own_lock = [&](uint32_t pipe) { return (c.reg[EACH(OTG, OTG_GLOBAL_CONTROL2, pipe)] >> 25 & 7) == pipe; };
#endif
    // Whether the adapter's link gets this pipe's picture
    const auto feeds = [&](uint32_t pipe) {
        const uint32_t f = front(pipe, Card::kHdmiLink);
        return c.reg[EACH(DIG, DIG_BE_CNTL, Card::kHdmiLink)] == (0x30000000 | kHdmiMode | 0x100u << f) && (c.reg[EACH(DIG, DIG_FE_CNTL, f)] & 7) == pipe && runs(pipe) && own_timing(pipe) && own_lock(pipe)
#if !DCN32
               && (!GFX10_1 || c.reg[EACH(DIG, DIG_CLOCK_PATTERN, Card::kHdmiLink)] == 0x1f)
#endif
            ;
    };
    std::vector<uint8_t> edid = Card::edid(); // its last mode becomes 4K at 60 Hz with short blanks, 533.25 MHz
    const uint8_t large[] = {0x4d, 0xd0, 0x00, 0xa0, 0xf0, 0x70, 0x3e, 0x80, 0x30, 0x20, 0x35, 0, 0, 0, 0, 0, 0, 0x1a};
    memcpy(&edid[90], large, sizeof large);
    edid[127] = 0;
    for (unsigned i = 0; i < 127; ++i) edid[127] = uint8_t(edid[127] - edid[i]);
    c.dp = DpMonitor(edid), c.dp.plugged = true, c.reg[REG(DMU, HPD0_DC_HPD_INT_STATUS)] = 0x12;
    uint64_t black = 0;
    const auto heads = NAVI(heads)(bus, dir, vbios, [&](uint64_t, uint64_t bytes) { black += bytes; });
    if (!heads || runs(0) || c.reg[EACH(DIG, DIG_BE_CNTL, Card::kHdmiLink)] & 0x7f00) return fail("the last picture stays");
    auto found = heads->monitors(0);
    if (found.size() != 2 || found[0].id != 1 || !found[0].displayPort || found[1].id != 2 || found[1].displayPort || found[0].hdmi || heads->monitors(1).size() != 1)
        return fail("they are not found");
#if !DCN32 // without the SMU's display clocks, a DisplayPort monitor must not wait for a mode that never comes
    const uint64_t features = std::exchange(c.features, 0);
    const auto slow = heads->monitors(0);
    c.features = features;
    for (size_t i = 0; i < 2; ++i)
        if (slow.size() != 2 || slow[i].modes.empty() || slow[i].modes.size() >= found[i].modes.size() ||
            std::any_of(slow[i].modes.begin(), slow[i].modes.end(), [](const windfall::Mode &m) { return m.clock > 170000; }))
            return fail("modes that need the SMU");
#endif
    const auto mode = [&](size_t i, uint32_t w) -> const windfall::Mode & {
        for (const windfall::Mode &m : found[i].modes)
            if (m.hdisplay == w) return m;
        return found[i].modes.at(99);
    };
    const windfall::displays::Picture a{5ull << 30, 2560, 1440, 2560 * 4}, b{6ull << 30, 1920, 1080, 1920 * 4}, small{7ull << 30, 1280, 720, 1280 * 4};
    const bool loud = found[0].monitor.pcm; // gfx10_sim's have no speakers
    heads->draw_black(a);
    if (black != 2560 * 1440 * 4) return fail("the black picture");
    heads->show(found[0], mode(0, 2560), a, 0);
    if (!c.dp.receives() || !runs(0) || !shared(1) || heads->sound(0) != loud || heads->link(0).lanes != 4) return fail("the first");
    c.display.clear();
    heads->show(found[1], mode(1, 1920), b, 1);
    for (size_t i = 0; i + 4 < c.display.size(); i += 5)
        if (c.display[i] == 1 && (c.display[i + 2] & 0xff) == Card::kLink) return fail("the second disturbs the first one's link");
    if (!c.dp.receives() || !runs(0) || !feeds(1) || !shared(3) || heads->sound(0) != loud || heads->sound(1) || memory_held() == DCN32)
        return fail("the second");
    if (c.held[PPCLK_DISPCLK] < 242) return fail("the display clock is too low for the first");
    if (c.reg[REG(DMU, OTG1_OTG_H_TOTAL)] != 2199 || c.reg[REG(DMU, OTG0_OTG_H_TOTAL)] != 2719 || c.reg[REG(DMU, MPCC1_MPCC_TOP_SEL)] != 1 ||
        c.reg[REG(DMU, MPCC1_MPCC_OPP_ID)] != 1 || c.reg[REG(DMU, MPC_OUT1_MUX)] != kSecondOut || c.reg[REG(DMU, ODM1_OPTC_DATA_SOURCE_SELECT)] != kSecondSource ||
        c.reg[REG(DMU, HUBPREQ1_DCSURF_PRIMARY_SURFACE_ADDRESS)] != uint32_t(kFbMc + b.vram) || c.reg[REG(DMU, HUBPREQ0_DCSURF_PRIMARY_SURFACE_ADDRESS)] != uint32_t(kFbMc + a.vram))
        return fail("a register of the second pipe");
    // Pictures and pointers of their own
    for (uint32_t i = 0; i < 2; ++i) c.reg[EACH(HUBPREQ, DCSURF_SURFACE_EARLIEST_INUSE, i)] = c.reg[EACH(HUBPREQ, DCSURF_PRIMARY_SURFACE_ADDRESS, i)];
    windfall::displays::Picture next = b;
    next.vram += 32u << 20;
    if (!heads->flip(next, 1) || heads->settled(1) || heads->flip(b, 1) || !heads->settled(0) || c.reg[REG(DMU, HUBPREQ1_DCSURF_PRIMARY_SURFACE_ADDRESS)] != uint32_t(kFbMc + next.vram))
        return fail("a flip");
    c.reg[REG(DMU, HUBPREQ1_DCSURF_SURFACE_EARLIEST_INUSE)] = uint32_t(kFbMc + next.vram);
    heads->pointer_image(8ull << 30, 1);
    if (!heads->settled(1) || !heads->pointer(true, 100, 50, 1) || !(c.reg[REG(DMU, CURSOR0_1_CURSOR_CONTROL)] & 1) || c.reg[REG(DMU, CURSOR0_0_CURSOR_CONTROL)] & 1 ||
        c.reg[REG(DMU, CURSOR0_1_CURSOR_SURFACE_ADDRESS)] != uint32_t(kFbMc + (8ull << 30)))
        return fail("the pointer");
    // At 4K half of the buffer is empty before the memory has changed its clock
    heads->show(found[0], mode(0, 3840), a, 0);
    if (!c.dp.receives() || !memory_held() || !feeds(1)) return fail("the memory clock is not held");
    // The first goes: the other gets all of the buffer, and the sound
    heads->hide(0);
    if (runs(0) || c.dp.on || !feeds(1) || !shared(2) || heads->sound(1) != loud || memory_held()) return fail("one that goes");
    // It comes back on another pipe, with a smaller picture
    heads->show(found[0], mode(0, 1920), small, 2);
    if (!c.dp.receives() || !runs(2) || !feeds(1) || c.reg[REG(DMU, HUBP2_DCSURF_PRI_VIEWPORT_DIMENSION)] != (720u << 16 | 1280) || c.reg[REG(DMU, DSCL2_SCL_MODE)] != 1 ||
        !(c.reg[EACH(DP, DP_VID_STREAM_CNTL, front(2, Card::kLink))] & 1))
        return fail("one that comes back on another pipe");
    if (heads->lost(found[0])) return fail("a link that isn't lost");
    c.dp.forget();
    if (!heads->lost(found[0])) return fail("a lost link");
    heads->show(found[0], mode(0, 1920), small, 2);
    if (heads->lost(found[0]) || !feeds(1)) return fail("a link that was lost");
    heads->hide(2), heads->standby(found[0]);
    if (c.dp.on || c.dp.dpcd[0x600] != 2 || !feeds(1)) return fail("standby");
    heads->show(found[0], mode(0, 1920), small, 2);
    if (!c.dp.receives()) return fail("after standby");
    // Cables, and a monitor that doesn't train
    const auto told = [&] {
        uint32_t ids[4] = {};
        for (unsigned i = 0; i < 64; ++i)
            for (uint32_t h = 0; h < 4; ++h) ids[h] |= heads->changed(h);
        return ids[0] == ids[1] && ids[1] == ids[2] && ids[2] == ids[3] ? ids[0] : ~0u;
    };
    if (told() || !heads->connected(found[0]) || !heads->same_monitor(found[0]) || !heads->same_monitor(found[1])) return fail("a change without one");
    c.dp.plugged = false, c.reg[REG(DMU, HPD0_DC_HPD_INT_STATUS)] = 0;
    if (told() != 1 || heads->connected(found[0]) || !heads->connected(found[1])) return fail("a cable that is pulled");
    c.dp.plugged = true, c.reg[REG(DMU, HPD0_DC_HPD_INT_STATUS)] = 0x12, c.dp.goodLanes = 0;
    bool refused = false;
    try {
        heads->show(found[0], mode(0, 1920), b, 2);
    } catch (const std::runtime_error &) {
        refused = true;
    }
    if (told() != 1 || !refused || runs(2) || !feeds(1) || !shared(2)) return fail("a dead cable");
    heads->hide(1);
#if DCN32
    if (c.announced()) return fail("sound without a monitor");
#endif
    return !runs(1) && !c.dp.problems;
#undef EACH
}

// macOS's displays on both (displays/desktop.hpp), over a kernel that has two displays with a picture in RAM and four for the card (the Pi 5), or only four (the Altra)
struct FakeKernel final : windfall::displays::Kernel {
    std::map<uint32_t, wf_display> there; // the card's displays that macOS has
    std::map<uint32_t, uint32_t> width;   // that it runs them at, instead of their first mode's
    unsigned gone = 0;
    const uint32_t inRam;
    explicit FakeKernel(uint32_t ram) : inRam(ram) {}
    bool off = false;                     // macOS turned them off
    uint32_t scanout(uint64_t out[8], int display) override {
        const auto at = there.find(uint32_t(display));
        if (at == there.end()) return 0;
        const wf_mode *m = &at->second.modes[0];
        for (uint32_t i = 0; width.count(at->first) && i < at->second.count; ++i)
            if (at->second.modes[i].hdisplay == width[at->first]) m = &at->second.modes[i];
        const uint64_t v[8] = {0, m->hdisplay | uint64_t(m->vdisplay) << 32, 0, uint64_t(m->clock) * 1000000 / m->htotal / m->vtotal | (off ? WF_SCANOUT_OFF : 0), 0, 0, 0, uint64_t(display) * 100};
        std::copy(v, v + 8, out);
        return 8;
    }
    windfall::displays::HostMonitors::Answer target(uint32_t, uint64_t *) override { return windfall::displays::HostMonitors::Answer::NoMonitor; }
    bool flip(uint32_t, uint32_t) override { return false; }
    void display(uint64_t what, uint64_t n, const wf_display *d, uint64_t out[2]) override {
        if (what == WF_DISPLAY_COUNT) out[0] = inRam + 4, out[1] = inRam;
        if (what == WF_DISPLAY_MODES) there[uint32_t(n)] = *d;
        if (what == WF_DISPLAY_GONE) there.erase(uint32_t(n)), ++gone;
    }
};
bool check_desktop(Card &c, const windfall::amdgpu::Bus &bus, const char *dir, const windfall::amdgpu::Gfx10Vbios &vbios, uint32_t inRam) {
    using namespace windfall::amdgpu;
    const auto fail = [](const char *what) { return printf("SIM: the desktop on two monitors: %s\n", what), false; };
    c.dp = DpMonitor(Card::edid()), c.dp.plugged = true, c.reg[REG(DMU, HPD0_DC_HPD_INT_STATUS)] = 0x12;
    const auto heads = NAVI(heads)(bus, dir, vbios, [](uint64_t, uint64_t) {});
    if (!heads) return fail("no display engine");
    FakeKernel kernel(inRam);
    const uint32_t a = inRam, b = inRam + 1; // macOS's displays on the monitors
    unsigned copies = 0;
    CopyRing ring{kFbMc, most_copy(DCN32), [&](const uint32_t *, uint32_t, uint32_t) { return ++copies; }, [](uint32_t) { return true; }, [] { return uint64_t(0); }};
    CopyRing window = ring;
    window.hostFrom = 0x80000000, window.hostTo = 0x90000000;
    Copier reads(window, 0);
    using Host = windfall::displays::Copier::Host;
    if (!reads.host(Host::Pointer, 0x8fff0000, 0x10000) || reads.host(Host::Pointer, 0x8fff0000, 0x10001) || reads.host(Host::Pointer, 0x7ffff000, 0x2000) ||
        reads.host(Host::Pointer, 0x80150bf8000, 0x10000)) return fail("host memory that the card doesn't reach");
    windfall::displays::Desktop desktop(*heads, [](uint64_t pictures, uint64_t) { return windfall::displays::Area{4ull << 30, (4ull << 30) + pictures}; },
                                        kernel, WF_CAP_DISPLAY | WF_CAP_DISPLAYS | WF_CAP_SCANOUT, true);
    uint32_t place = 0;
    desktop.open([&](bool) { return std::make_unique<Copier>(ring, place++); });
    if (place != 4 + inRam) return fail("the copiers");
#define EACH(block, name, i) (REG(DMU, block##0_##name) + (i) * (REG(DMU, block##1_##name) - REG(DMU, block##0_##name)))
    const auto runs = [&](uint32_t pipe) { return c.reg[EACH(OTG, OTG_CONTROL, pipe)] >> 16 & 1; };
    const auto wide = [&](uint32_t pipe) { return c.reg[EACH(OTG, OTG_H_BLANK_START_END, pipe)] & 0xffff; };
    const auto ticks = [&](unsigned n) {
        for (; n; --n) {
            for (uint32_t i = 0; i < 4; ++i) c.reg[EACH(HUBPREQ, DCSURF_SURFACE_EARLIEST_INUSE, i)] = c.reg[EACH(HUBPREQ, DCSURF_PRIMARY_SURFACE_ADDRESS, i)];
            desktop.tick();
        }
    };
    ticks(4096);
    if (desktop.lit() != 3 || kernel.there.size() != 2 || !kernel.there.count(a) || !kernel.there.count(b) || !runs(0) || !runs(1) || !c.dp.receives()) return fail("they don't come");
    const uint32_t before = wide(1); // another mode for the second
    kernel.width[b] = 1280;
    ticks(64);
    if (wide(1) == before || !runs(0) || !c.dp.receives()) return fail("a mode of its own");
    kernel.off = true, ticks(64);
    if (runs(0) || runs(1) || kernel.there.size() != 2 || c.dp.on) return fail("macOS's sleep");
    kernel.off = false, ticks(64);
    if (!runs(0) || !runs(1) || !c.dp.receives()) return fail("after sleep");
    ticks(12000); // longer than a monitor may take to wake
    c.dp.plugged = false, c.dp.forget(), c.reg[REG(DMU, HPD0_DC_HPD_INT_STATUS)] = 0;
    ticks(4096);
    if (kernel.gone != 1 || kernel.there.count(a) || !kernel.there.count(b) || runs(0) || !runs(1)) return fail("a cable that is pulled");
    c.dp.plugged = true, c.reg[REG(DMU, HPD0_DC_HPD_INT_STATUS)] = 0x12;
    ticks(4096);
    if (kernel.there.size() != 2 || !runs(0) || !runs(1) || !c.dp.receives()) return fail("a cable that comes back");
    desktop.end();
    heads->hide(0), heads->hide(1);
    return !runs(0) && !runs(1) && !c.dp.problems;
#undef EACH
}
bool check_desktop(Card &c, const windfall::amdgpu::Bus &bus, const char *dir, const windfall::amdgpu::Gfx10Vbios &vbios) {
    return check_desktop(c, bus, dir, vbios, 2) && check_desktop(c, bus, dir, vbios, 0);
}
