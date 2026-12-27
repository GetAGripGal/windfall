// SPDX-License-Identifier: MIT
// Part of gsp_sim.cpp's Card: the display engine, and the firmware's side of it. An HDMI monitor on display 0x100 and empty
// DisplayPort connectors on 0x200 to 0x800, as on the RTX 3060. What the monitor would show is compared with the picture in VRAM.

struct DisplayChannel {
    uint64_t commands = 0;
    uint32_t get = 0, handle = 0;
    std::map<uint32_t, uint32_t> next, used; // settings, by method: written, and taken over by an update
    bool open = false, waits = false;        // waits: for the other channel's update
};
DisplayChannel screenCore, screenWindow;
uint64_t screenMemory = 0;
std::map<uint32_t, uint32_t> infoframe;
uint32_t sorOf = 0, sorNumber = 1; // which display has a SOR; not number 0, so that a mix-up with the head shows
bool hdmiOn = false, picture = false, flushed = true;
uint32_t pictures = 0, flips = 0;
uint32_t pictureWidth = 1280, pictureHeight = 720; // expected; other sizes than 1280x720 aren't the test picture
bool testPicture = true, pointerBuffer = false, pointerOpen = false;
uint32_t pointerNext = 0, pointerAt = 0, pointerRoom = 4;
uint64_t pictureAt = 0, pointerPicture = 0;

static Bytes monitor_edid() {
    Bytes e(256);
    windfall::one_mode_edid(nullptr, *windfall::cta_mode(4), e.data());
    e[126] = 1;
    e[127] = uint8_t(e[127] - 1);
    const uint8_t cta[] = {2, 3, 4 + 6, 0, 0x65, 0x03, 0x0c, 0x00, 0x10, 0x00}; // HDMI, at 1.0.0.0
    std::copy(std::begin(cta), std::end(cta), e.begin() + 128);
    uint8_t sum = 0;
    for (size_t i = 128; i < 255; i++) sum = uint8_t(sum + e[i]);
    e[255] = uint8_t(-sum);
    return e;
}
static constexpr uint32_t kDisplays = 0xf00;

// The firmware's calls. False: not one of the display's
bool display_control(uint32_t client, uint32_t object, uint32_t command, const Bytes &p, Bytes &b) {
    const bool internal = command == 0x20800a01 || command == 0x20800a49 || command == 0x20800a58;
    if (!internal && command >> 16 != 0x73) return false;
    if (internal) CHECK(client == 0xc1e00004 && object == 0xcaf00001);
    else CHECK(class_of(client, object) == 0x73 && at<uint32_t>(p, 0) == 0);
    const auto display = [&] {
        const uint32_t d = at<uint32_t>(p, 4);
        CHECK(d && !(d & (d - 1)) && d & kDisplays);
        return d;
    };
    switch (command) {
    case 0x20800a49:
        CHECK(p.size() == 24 && at<uint64_t>(p, 8) == 0x10000 && at<uint32_t>(p, 16) == 2 && at<uint32_t>(p, 20) == 2 && !screenMemory);
        screenMemory = at<uint64_t>(p, 0);
        CHECK(!(screenMemory & 0xffff));
        for (uint32_t i = 0; i < 0x10000; i += 4) CHECK(vram<uint32_t>(screenMemory + i) == 0);
        break;
    case 0x20800a01:
        CHECK(p == Bytes(36));
        set(b, 24 + 4, 0xffu);
        break;
    case 0x20800a58: {
        const uint32_t cls = at<uint32_t>(p, 0x1c);
        if (cls == 0xc67a) { // the pointer's has no memory
            for (uint32_t i = 0; i < 0x38; i += 4) CHECK(at<uint32_t>(p, i) == (i == 0x1c ? cls : i == 0x30 ? 1u : 0u));
            pointerBuffer = true;
            break;
        }
        CHECK(p.size() == 0x38 && at<uint32_t>(p, 0) == 2 && at<uint64_t>(p, 16) == 4095 && at<uint32_t>(p, 0x18) == 0 && at<uint32_t>(p, 0x20) == 0);
        CHECK(at<uint32_t>(p, 0x24) == 1 && at<uint32_t>(p, 0x28) == 1 && at<uint32_t>(p, 0x2c) == 0 && at<uint32_t>(p, 0x30) == 1);
        CHECK(cls == 0xc67d || cls == 0xc67e);
        DisplayChannel &c = cls == 0xc67d ? screenCore : screenWindow;
        CHECK(!c.open);
        c.commands = at<uint64_t>(p, 8);
        CHECK(c.commands && !(c.commands & 4095));
        break;
    }
    case 0x731365: CHECK(p.size() == 4); break;
    case 0x730102: CHECK(p == Bytes(12)); set(b, 24 + 8, 4u); break;
    case 0x730287: CHECK(p == Bytes(8)); set(b, 24 + 4, 0xfu); break;
    case 0x730107: CHECK(p == Bytes(12)); set(b, 24 + 4, kDisplays); break;
    case 0x73028b:
        CHECK(p.size() == 56);
        set(b, 24 + 12, 2u);
        set(b, 24 + 16, display() == 0x100 ? 1u : 8u);
        break;
    case 0x730250:
        CHECK(p.size() == 72);
        set(b, 24 + 16, 1u);
        set(b, 24 + 24, display() == 0x100 ? 0x61u : 0x46u);
        break;
    case 0x730108:
        CHECK(p.size() == 16 && at<uint32_t>(p, 4) == 0);
        set(b, 24 + 8, at<uint32_t>(p, 8) & (fault == NO_MONITOR ? 0u : 0x100u));
        break;
    case 0x730245: {
        CHECK(p.size() == 16 + 2048 && display() == 0x100);
        const Bytes e = monitor_edid();
        set(b, 24 + 8, uint32_t(e.size()));
        std::copy(e.begin(), e.end(), b.begin() + 24 + 16);
        break;
    }
    case 0x731152:
        CHECK(p.size() == 80 && p[8] == 0 && display() == 0x100 && screenCore.open);
        sorOf = display();
        set(b, 24 + 40 + sorNumber * 8, sorOf);
        break;
    case 0x730293: CHECK(p.size() == 12 && display() == sorOf && at<uint32_t>(p, 8) == 0); break;
    case 0x730273: CHECK(p.size() == 12 && display() == sorOf && p[8] == 1); hdmiOn = true; break;
    default: bad("display command 0x%x", command);
    }
    return true;
}
void display_object(uint32_t cls, uint32_t above, uint32_t object, const Bytes &a) {
    if (cls == 0x73 || cls == 0xc670) {
        CHECK(above == 0x80 && a.empty() && screenMemory && (cls == 0x73 || object == 0xc6700000));
        return;
    }
    CHECK(above == 0xc670 && object == cls << 16);
    if (cls == 0xc67a) {
        CHECK(a == Bytes(16) && pointerBuffer && !pointerOpen);
        pointerOpen = true;
        return;
    }
    CHECK(a.size() == 0x28);
    for (uint32_t i = 0; i < 0x28; i += 4) CHECK(at<uint32_t>(a, i) == (i == 0x20 ? 1u : 0u));
    DisplayChannel &c = cls == 0xc67d ? screenCore : screenWindow;
    CHECK(c.commands && !c.open);
    c.open = true;
    c.get = 0;
}
void display_free(uint32_t cls) {
    if (cls == 0xc67a) pointerOpen = pointerBuffer = false;
    if (cls != 0xc67d && cls != 0xc67e) return;
    CHECK(!picture); // it is taken off first
    (cls == 0xc67d ? screenCore : screenWindow) = {};
}

bool display_read(uint32_t r, uint32_t &v) {
    if (r == 0x70000) v = 0, flushed = true;
    else if (r == 0x680004) v = screenCore.get;
    else if (r == 0x690004) v = screenWindow.get;
    else if (r == 0x6d8008) v = pointerOpen ? pointerRoom : 0;
    else if (r == 0x616330) v = picture ? uint32_t(time / 20 % 750) : 0;
    else if (r == 0x6f0000) v = infoframe[r];
    else return false;
    return true;
}
bool display_write(uint32_t r, uint32_t v) {
    if (r == 0x70000) CHECK(v == 1);
    else if (r == 0x680000) display_commands(screenCore, 0, v);
    else if (r == 0x690000) display_commands(screenWindow, 1, v);
    else if (r == 0x6d8208 || r == 0x6d8200) {
        CHECK(pointerOpen && pointerRoom && (r & 8 || v == 1));
        (r & 8 ? pointerNext : pointerAt) = r & 8 ? v : pointerNext;
    }
    else if (r >= 0x6f0000 && r < 0x6f001c) {
        CHECK(r == 0x6f0000 || !(infoframe[0x6f0000] & 1)); // changed only while it isn't sent
        infoframe[r] = v;
    } else return false;
    return true;
}
void display_commands(DisplayChannel &c, uint32_t id, uint32_t put) {
    CHECK(c.open && flushed && put < 4096 && !(put & 3));
    flushed = false;
    for (uint32_t steps = 0; c.get != put && steps < 1024; steps++) {
        const uint32_t header = vram<uint32_t>(c.commands + c.get);
        if (header >> 29 == 1) {
            c.get = header & 0xffc;
            continue;
        }
        const uint32_t count = header >> 18 & 0x3ff;
        uint32_t method = header & 0x3ffc;
        CHECK(!(header >> 28) && count && !(header & 0x3c003) && c.get + 4 + count * 4 <= put);
        for (uint32_t i = 0; i < count; i++, method += 4) {
            const uint32_t v = vram<uint32_t>(c.commands + c.get + 4 + i * 4);
            c.next[method] = v;
            if (method == 0x200) display_update(c, id, v);
        }
        c.get += 4 + count * 4;
    }
    CHECK(c.get == put);
}
// The memory behind a name, for one channel
std::pair<uint64_t, uint64_t> named(uint32_t id, uint32_t handle, bool hugePages) {
    uint32_t slot = id << 6;
    for (uint32_t h = handle; h; h >>= 10) slot ^= h & 1023;
    for (uint32_t i = 0; i < 1024; i++, slot = (slot + 1) & 1023) {
        const uint32_t name = vram<uint32_t>(screenMemory + slot * 8), context = vram<uint32_t>(screenMemory + slot * 8 + 4);
        if (!name) break;
        if (name != handle || context >> 25 != id) continue;
        CHECK((context & 0x3fff) == 3); // the client's number
        const uint64_t o = screenMemory + (context >> 9 & 0xffe0);
        CHECK(o >= screenMemory + 0x2000 && vram<uint32_t>(o) == (hugePages ? 5u : 0x45u));
        const auto wide = [&](uint64_t a) { return (uint64_t(vram<uint32_t>(a + 4)) << 32 | vram<uint32_t>(a)) << 8; };
        return {wide(o + 4), wide(o + 12) + 255};
    }
    bad("channel %u knows no memory 0x%x", id, handle);
    return {0, 0};
}
void display_update(DisplayChannel &c, uint32_t id, uint32_t v) {
    CHECK(v == 1);
    c.waits = true;
    const bool together = id ? c.next[0x370] & 1 : c.next[0x21c] & 1;
    if (id && !c.next[0x370]) { // the window alone: another picture like the last
        const uint32_t before = std::exchange(c.used[0x260], c.next[0x260]);
        c.used[0x370] = c.used[0x374] = 0;
        CHECK(picture && before && c.used == c.next && !c.next[0x374]);
        pictureAt = uint64_t(c.next[0x260]) << 8;
        flips++;
        c.waits = false;
        return;
    }
    if (id) CHECK(c.next[0x370] == 1 && c.next[0x374] == 1);
    if (together && !(screenCore.waits && screenWindow.waits)) return;
    for (DisplayChannel *x : {&screenCore, &screenWindow})
        if (x->waits) x->used = x->next, x->waits = false;
    CHECK(screenCore.used[0x20c] == 0x1000 && screenCore.used[0x218] == 0);
    display_check(together);
    if (fault == DISPLAY_HANGS) return;
    const auto notifier = named(0, screenCore.used[0x208], false);
    CHECK(notifier.second == notifier.first + 4095);
    set_vram(notifier.first, 2u << 30);
}
void display_check(bool together) {
    auto &s = screenCore.used;
    auto &w = screenWindow.used;
    const uint32_t sor = s[0x300 + sorNumber * 0x20];
    CHECK(!s[0x300]);
    if (!sor) { // taken off
        CHECK(together && !w[0x240] && !w[0x444] && !s[0x2288] && !(s[0x209c] >> 31) && !s[0x2088]);
        picture = false;
        return;
    }
    // 1280x720 at 60 Hz, counted from the second pixel and line of the syncs: 40 and 5 wide, 220 and 20 before the picture
    CHECK(sor == 0x101 && sorOf == 0x100 && s[0x2020] == 0x100 && hdmiOn);
    CHECK(s[0x2064] == (750u << 16 | 1650) && s[0x2068] == (4u << 16 | 39) && s[0x206c] == (24u << 16 | 259) && s[0x2070] == (744u << 16 | 1539));
    CHECK(s[0x200c] == 74250000 && s[0x2028] == 74250000 && s[0x2074] == 1 && !s[0x2008] && !s[0x2000] && !s[0x2018]);
    const uint32_t size = pictureHeight << 16 | pictureWidth, pitch = w[0x230] * 64;
    CHECK(s[0x204c] == size && s[0x2058] == (720u << 16 | 1280) && s[0x2004] == (0x3fu << 26 | 4 << 4) && s[0x2030] == 0x1114);
    for (uint32_t i = 0; i < 8; i++) CHECK(s[0x1000 + i * 0x80] == i / 2 && s[0x1004 + i * 0x80] == 0xf && s[0x1010 + i * 0x80] == 0x117fff);
    CHECK((infoframe[0x6f0000] & 1) && infoframe[0x6f0008] == 0x0d0282);
    uint32_t sum = 0x82 + 2 + 13;
    for (uint32_t r = 0x6f000c; r <= 0x6f0018; r += 4)
        for (uint32_t i = 0; i < 4; i++) sum += infoframe[r] >> 8 * i & 0xff;
    CHECK(!(sum & 0xff) && (infoframe[0x6f0010] & 0xff) == 4); // format 4
    if (!together) return; // the windows' heads may only change without a window
    CHECK(s[0x2280] == (1 | 2 << 2 | 1029 << 8) && s[0x2284] == ~0u && w[0x440] == (2 << 2 | 1029 << 8));
    const uint64_t output = named(0, s[0x2288], false).first + (uint64_t(s[0x228c]) << 8), input = named(1, w[0x444], false).first + (uint64_t(w[0x448]) << 8);
    const auto memory = named(1, w[0x240], true);
    const uint64_t pixels = memory.first + (uint64_t(w[0x260]) << 8);
    CHECK(memory.second == kVram - 1 && w[0x224] == size && w[0x298] == w[0x224] && w[0x2a4] == w[0x224] && !w[0x290] && !w[0x228]);
    CHECK(w[0x22c] == 0xcf && pitch >= pictureWidth * 4 && pitch < pictureWidth * 4 + 256 && w[0x308] == 1 && w[0x2ec] == 0xff0 && w[0x2f0] == 0xff && w[0x2f4] == 0x4422);
    for (uint32_t i = 0; i < 12; i++) CHECK(w[0x400 + i * 4] == (i % 5 ? 0u : 0x10000u));
    named(1, w[0x21c], false);
    // Pixel by pixel: 8 bits to 10, through both tables, and back
    uint8_t through[256];
    for (uint32_t i = 0; i < 256; i++) {
        const uint32_t half = vram<uint32_t>(input + 0x20 + (i << 2 | i >> 6) * 8) & 0xffff;
        const double value = half ? (1 + (half & 1023) / 1024.0) * double(1u << (half >> 10)) / 32768.0 : 0; // 0 to 1
        const auto place = std::min(1023u, uint32_t(value * 1024));
        through[i] = uint8_t((vram<uint32_t>(output + 0x20 + place * 8) & 0xffff) >> 8);
        CHECK(through[i] == i);
    }
    pictureAt = pixels;
    if (pointerOpen) {
        CHECK(s[0x209c] == 0x800002cf && s[0x20a0] == 0x72ff);
        pointerPicture = named(0, s[0x2088], false).first + (uint64_t(s[0x2090]) << 8);
    }
    picture = true;
    pictures++;
    if (!testPicture) return;
    static constexpr uint32_t kBars[] = {0xffffff, 0xffff00, 0x00ffff, 0x00ff00, 0xff00ff, 0xff0000, 0x0000ff, 0};
    for (uint32_t i = 0; i < 8; i++) CHECK((vram<uint32_t>(pixels + 100 * 5120 + (i * 160 + 80) * 4) & 0xffffff) == kBars[i]);
    for (const uint32_t at : {0u, 1279u, 719u * 1280, 720u * 1280 - 1}) CHECK((vram<uint32_t>(pixels + at * 4) & 0xffffff) == 0xffffff);
    CHECK((vram<uint32_t>(pixels + 600 * 5120 + 640 * 4) & 0xffffff) == 0x7f7f7f);
}
