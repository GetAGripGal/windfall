// SPDX-License-Identifier: MIT
// Several monitors at once on DCN 3.0, 3.2 and 4.0.1; part of navi_display.inc. Each head is a pipe of the same number, with a
// link of its own. What the pipes share: the buffer, the display clocks (never lowered under another monitor), and the
// memory's permission to change its clock.
struct NaviHeads final : displays::Heads {
    static_assert(kMost <= kPipes);
    struct Head {
        bool on = false;
        Port port{};
        windfall::Mode mode{};
        windfall::Monitor monitor;
        windfall::DpLink link;
        Gfx10Screen screen;
        uint64_t image = 0;    // the pointer's, in VRAM
        bool linked = true;    // as looked at last
        uint32_t changed = 0;  // outputs, since its caller last asked
        uint32_t dry = 0;      // looks since the mode was set that found it short of pixels
    };
    const Bus &bus;
    const std::string fwDir;
    const Gfx10Vbios &vbios;
    const Fill fill;
    Gpu g;
    std::vector<Port> ports; // an output's id is 1 << its place here
    std::array<Head, kMost> heads;
    uint32_t there = 0;       // outputs with something plugged in
    unsigned looks = 0;
    bool held = false;        // the memory clock, for the buffer's sake

    NaviHeads(const Bus &b, const char *dir, const Gfx10Vbios &v, Fill f) : bus(b), fwDir(dir), vbios(v), fill(std::move(f)), g(b) {}
    bool start() {
        Port any{};
        if (!open_gpu(g, false) || !start_dmub(g, fwDir.c_str(), vbios) || !open_port(g, vbios, any)) return false;
        ports = list_ports(vbios);
        if (size_t(vbios.connector) < ports.size()) ports = {ports[size_t(vbios.connector)]}; // --connector
        // What UEFI or an earlier program left. Only a few links can be told apart, so none may stay on
        for (uint32_t pipe = 0; pipe < kPipes; ++pipe) {
            Port now{};
            const bool sends = link_in_use(g, pipe, now);
            now.pipe = pipe;
            if (g.rd(DCN_REG(OTG, OTG_CONTROL, pipe)) & 1) {
                if (!sends || !stop_pipe(g, vbios, now)) printf("Pipe %u ran without a link that this code knows\n", pipe), halt(pipe);
            } else if (sends) switch_link_off(g, vbios, now);
            if (sends) let_go(now);
        }
        there = plugged();
        return true;
    }
    void halt(uint32_t pipe) {
        const uint32_t otg = DCN_REG(OTG, OTG_CONTROL, pipe);
        g.wr(otg, g.rd(otg) & ~1u);
        sleep_us(40000);
    }
    void let_go(const Port &p) { update(g, DCN_REG(DIG, DIG_BE_CNTL, p.phy), 0x7fu << 8, 0); } // DIG_FE_SOURCE_SELECT

    Port &port_of(uint32_t id) { return ports.at(size_t(std::countr_zero(id))); }
    uint32_t plugged() const {
        uint32_t ids = 0;
        for (size_t i = 0; i < ports.size(); ++i) ids |= uint32_t(monitor_there(g, ports[i])) << i;
        return ids;
    }
    uint32_t lit(uint32_t but = kMost) const { // pipes, as bits
        uint32_t bits = 0;
        for (uint32_t i = 0; i < kMost; ++i) bits |= uint32_t(heads[i].on && i != but) << i;
        return bits;
    }

    std::vector<displays::Output> monitors(uint32_t leave) override {
        std::vector<displays::Output> all;
        const uint32_t most = fastest_pixels(g);
        for (size_t i = 0; i < ports.size(); ++i) {
            Port &p = ports[i];
            if (leave >> i & 1 || !monitor_there(g, p)) continue;
            displays::Output o;
            std::vector<uint8_t> edid;
            look_at_port(g, p);
            if (!read_monitor(g, p, o.monitor, edid)) continue;
            o.id = 1u << i, o.hdmi = !p.displayPort, o.displayPort = p.dp;
            o.name = std::string(p.displayPort ? "DisplayPort" : "HDMI") + " (connector " + std::to_string(i) + ")";
            memcpy(o.edid, edid.data(), sizeof o.edid);
            o.modes = usable_modes(o.monitor);
            std::erase_if(o.modes, [&](const windfall::Mode &m) { return m.clock > most; });
            all.push_back(std::move(o));
        }
        return all;
    }
    bool connected(const displays::Output &o) override {
        const Port &p = port_of(o.id);
        uint8_t count = 1;
        if (!monitor_there(g, p)) return false;
        return !p.dp || !windfall::dp_read(aux_channel(g, p), 0x200, &count, 1) || count & 0x3f; // an adapter stays when its monitor goes
    }
    bool same_monitor(const displays::Output &o) override {
        uint8_t edid[128];
        return read_edid(g, port_of(o.id), 0, edid) && !memcmp(edid, o.edid, sizeof edid);
    }
    // The hot-plug pins, and every four seconds whether a DisplayPort monitor still receives its link
    uint32_t changed(uint32_t head) override {
        Head &h = heads.at(head);
        if (++looks % (16 * kMost) == 0) {
            const uint32_t now = plugged();
            for (Head &x : heads) x.changed |= now ^ there;
            there = now;
        }
        if (looks / (1024 * kMost) % kMost == head && looks % (1024 * kMost) / kMost == 512 && h.on && h.port.dp) {
            bool answered = false;
            const bool linked = windfall::dp_link_ok(aux_channel(g, h.port), answered) || !answered;
            if (h.linked && !linked) h.changed |= id_of(h);
            h.linked = linked;
        }
        if (looks / (1024 * kMost) % kMost == head && looks % (1024 * kMost) / kMost == 256 && h.on && g.rd(underflow_of(head)) >> 10 & 1) {
            if (std::has_single_bit(++h.dry)) printf("Pipe %u RUNS DRY, found %u times\n", head, h.dry), fflush(stdout);
            clear_underflow(g, head);
        }
        return std::exchange(h.changed, 0);
    }
    uint32_t id_of(const Head &h) const {
        for (size_t i = 0; i < ports.size(); ++i)
            if (ports[i].phy == h.port.phy) return 1u << i;
        return 0;
    }
    bool tells() const override { return true; }

    void draw_black(const displays::Picture &p) override { fill(p.vram, uint64_t(p.pitch) * p.height); }
    void show(const displays::Output &o, const windfall::Mode &m, const displays::Picture &p, uint32_t head) override {
        Head &h = heads.at(head);
        const uint32_t others = lit(head);
        for (uint32_t i = 0; i < kMost; ++i) // a link has one pipe
            if (i != head && heads[i].on && heads[i].port.phy == port_of(o.id).phy) displays::fail("%s already has another picture", o.name.c_str());
        Port port = port_of(o.id);
        port.pipe = head, port.others = others;
        h.on = false;
        if (!make_room(head, m, others)) displays::fail("the memory clock can't be held for another monitor");
        if (!set_mode(g, fwDir.c_str(), vbios, port, m, &o.monitor, &h.link)) {
            h.port = port;
            off(head);
            settle();
            displays::fail("%s takes no picture of %ux%u", o.name.c_str(), m.hdisplay, m.vdisplay);
        }
        h.port = port, h.mode = m, h.monitor = o.monitor, h.on = true, h.linked = true, h.dry = 0;
        if (!port.dp) h.link = {};
        show_picture(g, head, g.mc(p.vram));
        h.screen = screen_of(g, head, port.hpd);
        if (p.width != m.hdisplay || p.height != m.vdisplay) {
            if (!screen_frame(bus, h.screen, p.width, p.height)) off(head), settle(), displays::fail("no pictures of %ux%u at %ux%u", p.width, p.height, m.hdisplay, m.vdisplay);
        }
        screen_cursor(bus, h.screen, 0, 0, 0);
        sleep_us(50000);
        const uint32_t input = clear_underflow(g, head);
        settle();
        for (uint32_t i = 0; i < kMost; ++i)
            if (heads[i].on && g.rd(i == head ? input : underflow_of(i)) >> 10 & 1) printf("Pipe %u RUNS DRY\n", i), clear_underflow(g, i);
        fflush(stdout);
    }
    uint32_t underflow_of(uint32_t pipe) const { return DCN_REG(ODM, OPTC_INPUT_GLOBAL_CONTROL, pipe); }
    bool flip(const displays::Picture &p, uint32_t head) override {
        const Head &h = heads.at(head);
        if (!h.on) return true;
        if (screen_flip_pending(bus, h.screen)) return false;
        screen_flip(bus, h.screen, g.mc(p.vram));
        return true;
    }
    bool settled(uint32_t head) override { return !heads.at(head).on || !screen_flip_pending(bus, heads[head].screen); }
    void pointer_image(uint64_t vram, uint32_t head) override { heads.at(head).image = vram; }
    bool pointer(bool on, int32_t x, int32_t y, uint32_t head) override {
        const Head &h = heads.at(head);
        if (h.on) screen_cursor(bus, h.screen, on ? g.mc(h.image) : 0, x, y);
        return true;
    }
    void hide(uint32_t head) override {
        if (!heads.at(head).on) return;
        off(head);
        settle();
    }
    void standby(const displays::Output &o) override { // left alone, a monitor may keep waking to look for a picture
        const Port &p = port_of(o.id);
        if (p.dp) windfall::dp_write(aux_channel(g, p), 0x600, uint8_t(2));
    }
    void off(uint32_t head) {
        Head &h = heads.at(head);
        h.port.others = lit(head);
        if (!stop_pipe(g, vbios, h.port)) printf("The link of pipe %u does not switch off\n", head), halt(head);
        let_go(h.port);
        h.on = false, h.link = {};
#if DCN32
        g.wr(DCN_REG(DCHUBBUB_DET, CTRL, head), 0);
        share_buffer(lit(), lit());
#endif
        if (!sound_is_on(g)) // the next monitor that can has it
            for (const Head &x : heads)
                if (x.on && !sound_is_on(g)) start_sound(g, x.port, x.mode.clock, x.monitor);
    }
    bool sound(uint32_t head) const override { return heads.at(head).on && sound_is_on(g, head); }
    bool lost(const displays::Output &o) override {
        const Port &p = port_of(o.id);
        bool answered = false;
        return p.dp && !windfall::dp_link_ok(aux_channel(g, p), answered) && answered;
    }
    windfall::DpLink link(uint32_t head) const override { return heads.at(head).link; }

#if DCN32
    // The buffer's share of each of `pipes`, for those that run. The ones that shrink go first, so that there is never too little.
    void share_buffer(uint32_t pipes, uint32_t running) {
        const uint32_t want = buffer_share(pipes);
        for (const bool shrink : {true, false})
            for (uint32_t i = 0; i < kMost; ++i) {
                const uint32_t r = DCN_REG(DCHUBBUB_DET, CTRL, i), has = g.rd(r) & 0x1f;
                if (!(running >> i & 1) || has == want || (has > want) != shrink) continue;
                g.wr(r, want);
                if (!wait_reg(g, r, 0x1fu << 8, want << 8, 100)) printf("Pipe %u's part of the buffer does not change\n", i); // DET0_SIZE_CURRENT
            }
    }
    // Whether every pipe's share lasts longer than a change of the memory clock, 404 us and the first request (dcn3_2_soc)
    static bool lasts(const windfall::Mode &m, uint32_t pipes) { return uint64_t(buffer_share(pipes)) * 65536 * 1000 / (uint64_t(m.clock) * 4) >= 450; }
    bool needs_hold(uint32_t head, const windfall::Mode *m) const { // m: that head's next mode
        const uint32_t pipes = lit(head) | uint32_t(m != nullptr) << head;
        bool ok = std::popcount(pipes) < 2 || !m || lasts(*m, pipes); // one monitor alone has run with changes at every mode
        for (uint32_t i = 0; i < kMost; ++i) ok &= std::popcount(pipes) < 2 || i == head || !heads[i].on || lasts(heads[i].mode, pipes);
        return !ok;
    }
    bool make_room(uint32_t head, const windfall::Mode &m, uint32_t others) {
        if (!held && needs_hold(head, &m)) {
            if (!hold_memory(g, true)) return false;
            held = true;
        }
        share_buffer(others | 1u << head, others);
        return true;
    }
    void settle() { if (held && !needs_hold(kMost, nullptr) && hold_memory(g, false)) held = false; }
#else
    bool make_room(uint32_t, const windfall::Mode &, uint32_t) { return true; } // set_mode() holds the memory clock
    // With one monitor the memory clock may change in its blanks. Those of several don't come at the same time
    void settle() {
        const uint32_t pipes = lit();
        if (std::popcount(pipes) == 1) allow_memory_changes(g, uint32_t(std::countr_zero(pipes)), heads[size_t(std::countr_zero(pipes))].mode);
        else if (pipes) count_display(g, false, uint32_t(std::popcount(pipes)));
    }
#endif
};

std::unique_ptr<displays::Heads> open_heads(const Bus &bus, const char *fwDir, const Gfx10Vbios &vbios, Fill fill) {
    auto heads = std::make_unique<NaviHeads>(bus, fwDir, vbios, std::move(fill));
    if (!heads->start()) return nullptr;
    return heads;
}
