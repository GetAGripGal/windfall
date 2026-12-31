// SPDX-License-Identifier: MIT
// Several monitors at once on Polaris (DCE 11.2); part of windfall_amdgpu.cpp. Each head is a CRTC of the same number, and each
// connector has a DIG, a transmitter and a clock of its own. The VBIOS's command tables set the modes.
struct PolarisHeads final : windfall::displays::Heads {
    struct Head {
        bool on = false;
        size_t con = 0;
        Plan plan;
        uint64_t image = 0;   // the pointer's, in VRAM
        bool linked = true;   // as looked at last
        uint32_t changed = 0; // outputs, since its caller last asked
    };
    const Device &d;
    const windfall::amdgpu::Bus &bus;
    atom::Context *const ctx;
    const windfall::amdgpu::Fill fill;
    const std::vector<Connector> cons; // an output's id is 1 << its place here
    const int only;                    // --connector, or -1
    std::vector<windfall::DpSink> links;
    std::array<Head, kMost> heads;
    uint32_t there = 0; // outputs with something plugged in
    unsigned looks = 0;
    bool held = false;  // the memory clock

    PolarisHeads(const Device &dev, const windfall::amdgpu::Bus &b, atom::Context *c, int connector, windfall::amdgpu::Fill f)
        : d(dev), bus(b), ctx(c), fill(std::move(f)), cons(connectors(dev, c)), only(connector), links(cons.size()) {
        for (const Connector &x : cons)
            if (x.hpd >= 0) d.mask(mmDC_HPD_CONTROL + kHpdOffset[x.hpd], 0, 0x10000000); // the pins read low without it
        usleep(20000);
        // What the firmware or an earlier program left
        for (const Connector &x : cons) {
            Plan p;
            p.con = x, p.quiet = true, p.dig = pick_dig(x);
            if (p.dig >= 0) transmitter(ctx, p, ATOM_TRANSMITTER_ACTION_DISABLE);
        }
        for (uint8_t n = 0; n < 6; ++n)
            if (d.rd(mmCRTC_CONTROL + kCrtcOffset[n]) & 1) stop_crtc(d, ctx, n);
        there = plugged();
    }

    bool pin(const Connector &c) const { return c.hpd >= 0 && d.rd(mmDC_HPD_INT_STATUS + kHpdOffset[c.hpd]) & 2u; }
    uint32_t plugged() const {
        uint32_t ids = 0;
        for (size_t i = 0; i < cons.size(); ++i) ids |= uint32_t(pin(cons[i])) << i;
        return ids;
    }
    static size_t place(const windfall::displays::Output &o) { return size_t(std::countr_zero(o.id)); }
    uint32_t lit(uint32_t but = kMost) const {
        uint32_t n = 0;
        for (uint32_t i = 0; i < kMost; ++i) n += heads[i].on && i != but;
        return n;
    }

    std::vector<windfall::displays::Output> monitors(uint32_t leave) override {
        std::vector<windfall::displays::Output> all;
        for (size_t i = 0; i < cons.size(); ++i) {
            const Connector &c = cons[i];
            if (leave >> i & 1 || (only >= 0 && size_t(only) != i)) continue;
            if (!dp_sink(d, ctx, c, links[i])) links[i] = {};
            const bool dp = links[i].lanes;
            uint8_t edid[256];
            const size_t got = !dp ? read_edid(ctx, c, edid) : links[i].monitor ? read_dp_edid(ctx, c, edid) : 0;
            windfall::displays::Output o;
            if (got) {
                if (!sendable(c, links[i], edid, got, o.monitor)) continue;
                memcpy(o.edid, edid, sizeof o.edid);
                o.modes = o.monitor.modes;
            } else if (!is_dp(c.id()) && pin(c)) {
                o.modes = {k1080p}; // a monitor without an EDID
            } else {
                continue;
            }
            o.id = 1u << i, o.hdmi = is_hdmi(c.id()), o.displayPort = dp;
            o.name = std::string(connector_name(c.id())) + " (connector " + std::to_string(i) + ")";
            all.push_back(std::move(o));
        }
        return all;
    }
    bool connected(const windfall::displays::Output &o) override {
        const Connector &c = cons.at(place(o));
        uint8_t count = 1, edid[256];
        if (!o.displayPort) return pin(c) || read_edid(ctx, c, edid); // some answer without raising the pin
        return pin(c) && (!windfall::dp_read(aux_channel(ctx, c), 0x200, &count, 1) || count & 0x3f); // an adapter stays when its monitor goes
    }
    bool same_monitor(const windfall::displays::Output &o) override {
        const Connector &c = cons.at(place(o));
        uint8_t edid[256] = {};
        if (!(o.displayPort ? read_dp_edid(ctx, c, edid) : read_edid(ctx, c, edid))) memset(edid, 0, sizeof edid);
        return !memcmp(edid, o.edid, sizeof o.edid);
    }
    // The hot-plug pins, and every four seconds whether a DisplayPort monitor still receives its link
    uint32_t changed(uint32_t head) override {
        Head &h = heads.at(head);
        if (++looks % (16 * kMost) == 0) {
            const uint32_t now = plugged();
            for (Head &x : heads) x.changed |= now ^ there;
            there = now;
        }
        if (looks / (1024 * kMost) % kMost == head && looks % (1024 * kMost) / kMost == 512 && h.on && h.plan.sink.lanes) {
            bool answered = false;
            const bool linked = windfall::dp_link_ok(aux_channel(ctx, h.plan.con), answered) || !answered;
            if (h.linked && !linked) h.changed |= 1u << h.con;
            h.linked = linked;
        }
        return std::exchange(h.changed, 0);
    }
    bool tells() const override {
        return std::all_of(cons.begin(), cons.end(), [](const Connector &c) { return c.hpd >= 0; });
    }

    void draw_black(const windfall::displays::Picture &p) override { fill(p.vram, uint64_t(p.pitch) * p.height); }
    void show(const windfall::displays::Output &o, const Mode &m, const windfall::displays::Picture &p, uint32_t head) override {
        Head &h = heads.at(head);
        const size_t con = place(o);
        for (uint32_t i = 0; i < kMost; ++i)
            if (i != head && heads[i].on && pick_dig(heads[i].plan.con) == pick_dig(cons.at(con))) windfall::displays::fail("%s already has another picture", o.name.c_str());
        if (h.on && h.con != con) off(head);
        Plan plan;
        plan.con = cons.at(con), plan.mode = m, plan.crtc = uint8_t(head), plan.sink = links[con], plan.fbOffset = p.vram;
        plan.width = p.width, plan.height = p.height, plan.quiet = true, plan.others = lit(head);
        plan.encoderMode = plan.sink.lanes ? ATOM_ENCODER_MODE_DP : m.clock > 165000 && is_hdmi(plan.con.id()) ? ATOM_ENCODER_MODE_HDMI : ATOM_ENCODER_MODE_DVI;
        settle(lit(head) + 1);
        const bool shown = !modeset(d, ctx, plan);
        h.plan = plan, h.con = con, h.on = true, h.linked = true;
        if (!shown) {
            off(head);
            settle(lit());
            windfall::displays::fail("%s takes no picture of %ux%u", o.name.c_str(), m.hdisplay, m.vdisplay);
        }
        fflush(stdout);
    }
    uint32_t crtc(uint32_t head) const { return kCrtcOffset[head]; }
    bool flip(const windfall::displays::Picture &p, uint32_t head) override {
        if (!heads.at(head).on) return true;
        if (flip_pending(d, crtc(head))) return false;
        windfall::dce11::flip(d, fb_base(d) + p.vram, {crtc(head)});
        return true;
    }
    bool settled(uint32_t head) override { return !heads.at(head).on || !flip_pending(d, crtc(head)); }
    void pointer_image(uint64_t vram, uint32_t head) override { heads.at(head).image = vram; }
    bool pointer(bool on, int32_t x, int32_t y, uint32_t head) override {
        const Head &h = heads.at(head);
        if (h.on) cursor(d, on ? fb_base(d) + h.image : 0, 128, 128, x, y, {crtc(head)});
        return true;
    }
    void hide(uint32_t head) override {
        if (!heads.at(head).on) return;
        off(head);
        settle(lit());
    }
    void standby(const windfall::displays::Output &o) override { // left alone, a monitor may keep waking to look for a picture
        if (o.displayPort) windfall::dp_write(aux_channel(ctx, cons.at(place(o))), 0x600, uint8_t(2));
    }
    void off(uint32_t head) {
        Head &h = heads.at(head);
        cursor(d, 0, 0, 0, 0, 0, {crtc(head)});
        disable(d, ctx, h.plan);
        h.on = false;
    }
    bool sound(uint32_t) const override { return false; }
    bool lost(const windfall::displays::Output &o) override {
        bool answered = false;
        return o.displayPort && !windfall::dp_link_ok(aux_channel(ctx, cons.at(place(o))), answered) && answered;
    }
    windfall::DpLink link(uint32_t head) const override {
        const Head &h = heads.at(head);
        return h.on && h.plan.sink.lanes ? h.plan.link : windfall::DpLink{0, 0};
    }
    // The memory clock changes in one monitor's vertical blank. Those of several don't come at the same time, so it stays at
    // its highest for them, as smu7_apply_state_adjust_rules has it.
    void settle(uint32_t running) {
        if ((running > 1) == held || !windfall::amdgpu::dpm_running(bus)) return;
        if (memory_levels(bus, running > 1)) held = running > 1;
        else printf("the SMC doesn't take the memory levels for %u monitors\n", running);
    }
};
