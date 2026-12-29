// SPDX-License-Identifier: MIT
#include "video_test.hpp"
#include "../video/stream.hpp"

#include <cerrno>
#include <cmath>
#include <cstring>
#include <map>

namespace windfall::nvidia {
namespace {

std::unique_ptr<windfall::video::Stream> reader(bool hevc) {
    if (hevc) return std::make_unique<windfall::video::HevcStream>();
    return std::make_unique<windfall::video::AvcStream>();
}

// Decodes a stream picture by picture. `show` gets each, cropped, in the order of showing: NV12, or P010
struct Decoding {
    Bus &bus;
    VideoEngines &engines;
    const VideoMemory &memory;
    bool hevc;
    std::function<void(const std::vector<uint8_t> &)> show;
    video::Nvdec::Patches patches{};
    uint32_t frames = 0, skipped = 0, damaged = 0;
    uint64_t us = 0;
    std::string error{}, note{};
    std::unique_ptr<windfall::video::Stream> stream = reader(hevc);
    std::unique_ptr<DecodeSession> session{};
    vcn::CodedFormat format{};
    std::map<int32_t, std::vector<uint8_t>> waiting{}; // for those that come before them
    std::vector<int32_t> orders{};

    void flush(size_t keep) {
        for (; waiting.size() > keep; waiting.erase(waiting.begin())) show(waiting.begin()->second);
    }
    bool add(const std::vector<windfall::video::Unit> &units) { // false: `error` says why
        vcn::Picture p;
        std::vector<uint8_t> slices;
        const auto result = stream->picture(units, p, slices);
        if (result == windfall::video::Stream::UNSUPPORTED) return error = "a kind of stream that the card doesn't decode", false;
        if (result != windfall::video::Stream::READY) return ++skipped, true;
        vcn::CodedFormat f;
        windfall::video::Crop crop;
        stream->format(f, crop);
        if (!session || f != format) {
            session.reset(); // gives its memory back first
            session = std::make_unique<DecodeSession>(engines, memory, 0, format = f, patches);
            if (!session->open()) return error = "no session to decode with", false;
        }
        const vcn::CodedLayout &l = session->layout();
        std::vector<uint8_t> out(l.output);
        const uint64_t begin = bus.now_us();
        if (!session->decode(slices.data(), p, out.data())) return error = "picture " + std::to_string(frames) + ": " + session->problem(), false;
        us += bus.now_us() - begin;
        if (!session->problem().empty() && damaged++ < 4) note += "\n    picture " + std::to_string(frames) + ", " + std::to_string(p.bytes) + " bytes, " + std::to_string(p.references) + " references: " + session->problem();
        if (stream->cut()) flush(0);
        const size_t row = crop.width * l.sample;
        std::vector<uint8_t> &picture = waiting[stream->order()];
        picture.clear(), orders.push_back(stream->order());
        for (uint32_t plane = 0; plane < 2; ++plane)
            for (uint32_t y = 0; y < crop.height >> plane; ++y) {
                const uint8_t *from = &out[size_t((plane ? vcn::align(f.height, 16) : 0) + (crop.y >> plane) + y) * l.pitch + crop.x * l.sample];
                picture.insert(picture.end(), from, from + row);
            }
        ++frames, flush(16);
        return true;
    }
};

// Smooth colors, a texture that moves and a box that moves the other way
std::vector<uint8_t> pattern(uint32_t width, uint32_t height, uint32_t n) {
    std::vector<uint8_t> p(size_t(width) * height * 3 / 2);
    for (uint32_t y = 0; y < height; ++y)
        for (uint32_t x = 0; x < width; ++x) {
            const uint32_t u = x + n * 3, v = y + n;
            uint32_t luma = 40 + x * 120 / width + ((u / 8 ^ v / 8) & 7) * 6;
            if (x - (width - 200 - n * 5) < 96 && y - height / 3 < 96) luma = (x ^ y) & 8 ? 200 : 60;
            p[size_t(y) * width + x] = uint8_t(luma);
        }
    for (uint32_t y = 0; y < height / 2; ++y)
        for (uint32_t x = 0; x < width; x += 2) {
            uint8_t *c = &p[size_t(height + y) * width + x];
            c[0] = uint8_t(80 + y * 90 / height + n), c[1] = uint8_t(170 - x * 80 / width);
        }
    return p;
}
double psnr(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b) {
    if (a.size() != b.size()) return 0;
    uint64_t sum = 0;
    for (size_t i = 0; i < a.size(); ++i) sum += uint64_t((a[i] - b[i]) * (a[i] - b[i]));
    return sum ? 10 * std::log10(255.0 * 255 * double(a.size()) / double(sum)) : 99;
}

struct Case { const char *name; uint32_t hevc, width, height, preset, bitrate, frames; };
constexpr Case kCases[] = {
    {"720p-fast.h264", 0, 1280, 720, 0, 0, 20},          {"720p-fast.hevc", 1, 1280, 720, 0, 0, 20},
    {"1080p-good.h264", 0, 1920, 1080, 2, 20000000, 30}, {"1080p-good.hevc", 1, 1920, 1080, 2, 20000000, 30},
    {"odd-size.h264", 0, 1366, 766, 2, 0, 5},            {"odd-size.hevc", 1, 1366, 766, 2, 0, 5},
    {"2160p-fast.h264", 0, 3840, 2160, 0, 60000000, 10}, {"2160p-good.hevc", 1, 3840, 2160, 2, 60000000, 10},
};

std::string round_trip(const Case &k, Bus &bus, VideoEngines &engines, const VideoMemory &memory, const std::string &out) {
    vcn::Format f;
    f.hevc = k.hevc, f.width = k.width, f.height = k.height, f.fpsNum = 60, f.fpsDen = 1, f.timing = 1, f.keyInterval = 15;
    f.preset = k.preset, f.profile = 100, f.bitrate = k.bitrate, f.peak = k.bitrate / 2 * 3, f.qp = 22;
    if (!vcn::usable(f)) return "not a usable format";
    std::vector<uint8_t> stream = video::parameter_sets(f);
    uint64_t us = 0;
    {
        EncodeSession e(engines, memory, 0, f);
        if (!e.open()) return "no session to encode with";
        const vcn::Layout &l = e.layout();
        std::vector<uint8_t> picture(l.input), coded(l.bitstream);
        for (uint32_t n = 0; n < k.frames; ++n) {
            const auto p = pattern(f.width, f.height, n);
            for (uint32_t y = 0; y < f.height * 3 / 2; ++y)
                memcpy(&picture[size_t(y < f.height ? y : l.height + y - f.height) * l.pitch], &p[size_t(y) * f.width], f.width);
            bool key = false;
            const uint64_t begin = bus.now_us();
            const uint32_t bytes = e.encode(picture.data(), false, coded.data(), key);
            us += bus.now_us() - begin;
            if (!bytes) return "picture " + std::to_string(n) + ": " + e.problem();
            stream.insert(stream.end(), coded.data(), coded.data() + bytes);
        }
    }
    if (!out.empty())
        if (FILE *file = fopen((out + "/" + k.name).c_str(), "wb")) fwrite(stream.data(), 1, stream.size(), file), fclose(file);
    double worst = 99;
    uint32_t shown = 0;
    Decoding d{.bus = bus, .engines = engines, .memory = memory, .hevc = k.hevc != 0, .show = [&](const std::vector<uint8_t> &p) { worst = std::min(worst, psnr(p, pattern(f.width, f.height, shown++))); }};
    for (const auto &units : windfall::video::pictures(stream, d.hevc))
        if (!d.add(units)) return "decoding, " + d.error;
    d.flush(0);
    char text[1400];
    snprintf(text, sizeof text, "%u pictures, %zu KiB, %.2f ms each to encode, %.2f ms to decode, at worst %.1f dB%s", shown, stream.size() >> 10,
             double(us) / k.frames / 1e3, double(d.us) / std::max(d.frames, 1u) / 1e3, worst, d.note.c_str());
    printf("%s: %s\n", k.name, text), fflush(stdout);
    if (shown != k.frames) return "pictures are missing";
    return worst < 30 ? "the pictures are wrong" : "";
}

// What has to stand behind the setup structure for 10 bits? Tries values until the first pictures are those in STREAM.want, which
// ffmpeg made. One that stops an engine costs that engine; the last one is left alone.
void find_setting(const std::string &name, const std::vector<uint8_t> &data, uint32_t width, Bus &bus, Compute &c, VideoEngines &engines, const VideoMemory &memory) {
    constexpr uint32_t kPictures = 10;
    std::vector<uint8_t> want;
    size_t have = 0;
    const auto units = windfall::video::pictures(data, true);
    const auto attempt = [&](const video::Nvdec::Patches &patches, std::string &error) { // the share of samples that are right in all but the first picture
        std::vector<uint8_t> got;
        Decoding d{.bus = bus, .engines = engines, .memory = memory, .hevc = true, .show = [&](const std::vector<uint8_t> &p) { got.insert(got.end(), p.begin(), p.end()); }, .patches = patches};
        for (size_t i = 0; i < units.size() && i < kPictures; ++i)
            if (!d.add(units[i])) break;
        d.flush(0);
        error = !d.error.empty() ? d.error : d.damaged ? "damaged" : "";
        const size_t picture = d.frames ? got.size() / d.frames : 0;
        if (want.empty() && picture) {
            want.resize(got.size());
            if (FILE *in = fopen((name + ".want").c_str(), "rb")) have = fread(want.data(), 1, want.size(), in), fclose(in);
        }
        size_t right = 0;
        std::sort(d.orders.begin(), d.orders.end());
        size_t whole = 0; // pictures that are shown before the first one that isn't decoded yet
        while (whole < d.orders.size() && d.orders[whole] == int32_t(whole)) ++whole;
        const size_t end = std::min(whole * picture, have);
        if (!picture || end <= picture) return 0.0;
        for (size_t i = picture; i + 1 < end; i += 2) right += got[i] == want[i] && got[i + 1] == want[i + 1];
        return double(right) / double((end - picture) / 2);
    };
    using S = video::nvdec_hevc_pic_s;
    struct Try { std::string name; video::Nvdec::Patches patches; };
    std::vector<Try> tries = {{"as it is", {}}};
    const auto with = [&](const std::string &what, uint32_t shown, uint32_t at, uint32_t mask, uint32_t value) {
        char text[24];
        snprintf(text, sizeof text, " 0x%x", shown);
        tries.push_back({what + text, {{at, mask, value}}});
    };
    // The word with the tiles' format, the GOB's height, 3 reserved bits for a "surface format", the start codes, the output's mode and
    // 8 reserved bits; then what is behind the structure, where high bits stop the engine: they lead out of the 2 MiB that are there
    constexpr uint32_t stride = offsetof(S, framestride), format = stride - 4, more = sizeof(S), idr = offsetof(S, IDR_picture_flag);
    for (uint32_t v = 1; v < 4; ++v) with("output mode", v, format, 0xff0000, v << 16);
    for (uint32_t v = 1; v < 8; ++v) with("surface format", v, format, 0xe0, v << 5);
    for (uint32_t v = 1; v < 8; ++v) with("output mode 1 and surface format", v, format, 0xff00e0, 1 << 16 | v << 5);
    for (uint32_t v = 1; v < 256; v <<= 1) with("reserved1", v, format, 0xff000000, v << 24);
    tries.push_back({"strides in bytes", {{stride, ~0u, width * 2}, {stride + 4, ~0u, width * 2}}});
    for (uint32_t v = 0x20; v <= 0x1000; v <<= 1) with("word 2 behind it", v, more + 8, ~0u, v);
    for (const uint32_t word : {0u, 1u, 3u, 4u, 5u})
        for (uint32_t v = 1; v <= 0x1000; v <<= 1) with("word " + std::to_string(word) + " behind it", v, more + word * 4, ~0u, v);
    for (uint32_t v = 1; v < 4; ++v) with("pattern", v, idr, 0xff000000, v << 24);
    for (uint32_t v = 0x10000; v; v <<= 1) with("reserved7", v >> 16, offsetof(S, sw_hdr_skip_length), 0xffff0000, v);
    for (uint32_t v = 1; v < 256; v <<= 1) with("reserved6", v, offsetof(S, num_ref_frames), 0xff00, v << 8);
    static_assert(format % 4 == 0 && idr % 4 == 0 && offsetof(S, sw_hdr_skip_length) % 4 == 0 && offsetof(S, num_ref_frames) % 4 == 0 && more % 4 == 0);
    double best = 0;
    uint32_t n = 0;
    const size_t lostBefore = engines.check(c);
    for (const auto &[what, patches] : tries) {
        std::string error;
        const double right = attempt(patches, error);
        if (!have) return void(printf("    no %s.want, so no search for the 10-bit setting\n", name.c_str()));
        ++n;
        const bool dead = !error.empty() && error != "damaged";
        if (right > best + 0.01 || n == 1 || dead)
            printf("    %s: %.1f%% right%s%s\n", what.c_str(), right * 100, error.empty() ? "" : ", ", error.c_str()), fflush(stdout);
        best = std::max(best, right);
        if (right == 1) break;
        if (dead) {
            c.watch(200000);
            if (engines.check(c) >= lostBefore + 2) return void(printf("    stopped: two engines are gone\n"));
        }
    }
    printf("    %u values tried, at best %.1f%% right\n", n, best * 100), fflush(stdout);
}

std::string decode_file(const std::string &name, Bus &bus, Compute &c, VideoEngines &engines, const VideoMemory &memory) {
    FILE *in = fopen(name.c_str(), "rb");
    if (!in) return strerror(errno);
    std::vector<uint8_t> data, part(1 << 20);
    for (size_t n; (n = fread(part.data(), 1, part.size(), in)) > 0;) data.insert(data.end(), part.data(), part.data() + n);
    fclose(in);
    FILE *out = fopen((name + ".yuv").c_str(), "wb");
    if (!out) return strerror(errno);
    bool written = true;
    Decoding d{.bus = bus, .engines = engines, .memory = memory, .hevc = !name.ends_with("264"), .show = [&](const std::vector<uint8_t> &p) { written &= fwrite(p.data(), 1, p.size(), out) == p.size(); }};
    for (const auto &units : windfall::video::pictures(data, d.hevc))
        if (!d.add(units)) break;
    d.flush(0);
    written &= !fclose(out);
    printf("%s: %u pictures, %u skipped, %u damaged, %.2f ms each%s\n", name.c_str(), d.frames, d.skipped, d.damaged, double(d.us) / std::max(d.frames, 1u) / 1e3,
           d.note.c_str());
    fflush(stdout);
    d.session.reset(); // its memory is free again only when nobody has any
    if (d.error.empty() && d.format.bits > 8) find_setting(name, data, vcn::align(d.format.width, 64), bus, c, engines, memory);
    return !d.error.empty() ? d.error : !written ? "can't write" : d.damaged ? "damaged pictures" : "";
}

} // namespace

VideoArena::VideoArena(uint64_t hostAddress, uint8_t *hostCpu, uint64_t hostBytes, uint64_t vramAddress, uint64_t vramBytes) {
    allocate = [=, this](uint64_t bytes, bool host, Piece &p) {
        uint64_t &taken = host ? hostTaken_ : vramTaken_;
        bytes = (bytes + 0xffff) & ~0xffffull;
        if (bytes > (host ? hostBytes : vramBytes) - taken) return printf("%llu MiB of %s memory are too much\n", (unsigned long long)bytes >> 20, host ? "host" : "card"), false;
        p = {(host ? hostAddress : vramAddress) + taken, host ? hostCpu + taken : nullptr, 0};
        taken += bytes, ++pieces_;
        return true;
    };
    release = [this](const Piece &) {
        if (!--pieces_) hostTaken_ = vramTaken_ = 0;
    };
}

uint32_t test_video(Bus &bus, Compute &c, VideoEngines &engines, const VideoMemory &memory, const std::string &out,
                    const std::vector<std::string> &files, const std::function<bool()> &stop) {
    if (!engines.decoders() || !engines.encoders()) return printf("the card has no video engines, or no copy engine for them\n"), 1;
    engines.probe(c);
    if (!engines.works()) printf("not every kind of engine works\n"), fflush(stdout);
    uint32_t bad = !engines.works();
    const auto run = [&](const std::string &name, const auto &test) {
        if (stop()) return;
        const size_t before = engines.check(c);
        const std::string error = test();
        if (!error.empty()) printf("%s: FAILED: %s\n", name.c_str(), error.c_str()), fflush(stdout), ++bad;
        c.watch(error.empty() ? 0 : 200000); // what the firmware has to say about it
        if (const size_t n = engines.check(c); n != before) printf("%zu channels are off the card now\n", n), fflush(stdout), bad += error.empty();
    };
    for (const std::string &name : files) run(name, [&] { return decode_file(name, bus, c, engines, memory); });
    for (const Case &k : kCases) run(k.name, [&] { return round_trip(k, bus, engines, memory, out); });
    return bad;
}

} // namespace windfall::nvidia
