// SPDX-License-Identifier: MIT
#include "video.hpp"
#include "parallel.hpp"

#include <cstring>

namespace windfall::nvidia {
namespace {

constexpr uint32_t kUserdGpPut = WF_NV_GP_PUT, kMostUnits = 4, kFenceStep = 256;
constexpr uint64_t kTimeout = 2000000; // us

} // namespace

VideoEngines::VideoEngines(Compute &c, Bus &bus) : bus_(bus), blackwell_(c.generation() == Generation::Blackwell) {
    const auto open = [&](Compute::Unit unit, Engines &to, const char *name, uint32_t most) {
        for (const auto &channel : c.open_units(unit, most)) {
            to.push_back(std::make_unique<Engine>());
            to.back()->channel = channel, to.back()->name = name;
        }
    };
    open(Compute::Unit::Copy, copiers_, "copy engine", 2), open(Compute::Unit::Decoder, decoders_, "decoder", kMostUnits), open(Compute::Unit::Encoder, encoders_, "encoder", kMostUnits);
    uint32_t n = 0;
    fences_ = c.host_buffer(3 * kMostUnits * kFenceStep);
    for (Engines *all : {&copiers_, &decoders_, &encoders_})
        for (auto &e : *all) {
            e->fence = reinterpret_cast<volatile uint32_t *>(fences_.host.cpu + n * kFenceStep);
            e->fenceAddress = fences_.address + n++ * kFenceStep;
        }
}

VideoEngines::Engine &VideoEngines::pick(const Engines &all, uint32_t which) {
    for (size_t i = 0; i < all.size(); ++i)
        if (Engine &e = *all[(which + i) % all.size()]; !e.lost) return e;
    return *all[which % all.size()];
}
bool VideoEngines::works() const {
    const auto any = [](const Engines &all) { return std::any_of(all.begin(), all.end(), [](const auto &e) { return !e->lost; }); };
    return any(copiers_) && any(decoders_) && any(encoders_);
}

bool VideoEngines::run(Engine &e, std::vector<uint32_t> commands, uint32_t release) {
    const std::lock_guard lock(e.mutex);
    if (e.lost) return false;
    const auto put = [&](uint32_t method, std::initializer_list<uint32_t> values) {
        commands.push_back(wf_nv_method(video::kVideoUnit, method, uint32_t(values.size())));
        commands.insert(commands.end(), values);
    };
    if (!e.begun) { // the first: which class this is
        e.begun = true;
        put(0, {e.channel.cls});
        std::rotate(commands.begin(), commands.end() - 2, commands.end());
    }
    const uint32_t value = ++e.value, slot = (value - 1) % Compute::kUnitSlots, index = (e.channel.put + value - 1) % WF_NV_RING_ENTRIES;
    put(0x240, {uint32_t(e.fenceAddress >> 32), uint32_t(e.fenceAddress), value});
    // Video engines: release, one word. The copy engine: that too, after flushing, without anything to copy
    put(release, {release == 0x304 ? 0 : 1u << 2 | 1u << 3});
    const uint64_t at = Compute::kUnitRing + slot * Compute::kUnitSlot;
    if (commands.size() * 4 > Compute::kUnitSlot) return false;
    for (size_t i = 0; i < commands.size(); ++i) bus_.bar1_wr32(e.channel.ring + at + i * 4, commands[i]);
    const uint64_t entry = wf_nv_entry(Compute::kVramBase + e.channel.ring + at, uint32_t(commands.size()));
    bus_.bar1_wr32(e.channel.ring + index * 8, uint32_t(entry));
    bus_.bar1_wr32(e.channel.ring + index * 8 + 4, uint32_t(entry >> 32));
    bus_.barrier();
    bus_.bar1_wr32(e.channel.userd + kUserdGpPut, (index + 1) % WF_NV_RING_ENTRIES);
    bus_.bar1_rd32(e.channel.userd + kUserdGpPut); // it has arrived
    bus_.wr32(WF_NV_DOORBELL, e.channel.doorbell);
    const uint64_t begin = bus_.now_us();
    const auto reached = [&] {
        bus_.sync(const_cast<const uint32_t *>(e.fence), sizeof *e.fence);
        return __atomic_load_n(e.fence, __ATOMIC_ACQUIRE) == value;
    };
    for (const uint64_t end = begin + kTimeout; !reached(); bus_.delay_us(20))
        if (e.lost || bus_.now_us() > end) return e.lost = true, false; // whatever it still does, nothing more goes in
    busy_ += bus_.now_us() - begin;
    bus_.barrier();
    return true;
}

bool VideoEngines::copy(uint32_t which, uint64_t to, uint64_t from, uint32_t bytes) {
    video::Methods m;
    m.put(0x400, uint32_t(from >> 32)), m.put(0x404, uint32_t(from));
    m.put(0x408, uint32_t(to >> 32)), m.put(0x40c, uint32_t(to));
    m.put(0x418, bytes), m.put(0x41c, 1);
    m.put(0x300, 2 | 1 << 2 | 1 << 7 | 1 << 8); // once the last one is done, with a flush, from rows to rows
    return run(pick(copiers_, which), std::move(m.words), 0x300);
}
bool VideoEngines::clear(uint32_t which, uint64_t at, uint64_t bytes) {
    constexpr uint64_t kMost = 1ull << 30;
    for (uint64_t done = 0; done < bytes; done += kMost) {
        const uint64_t to = at + done;
        video::Methods m;
        m.put(0x700, 0), m.put(0x708, 4 | 3 << 16); // a constant, of four bytes
        m.put(0x408, uint32_t(to >> 32)), m.put(0x40c, uint32_t(to));
        m.put(0x418, uint32_t(std::min(bytes - done, kMost) / 4)), m.put(0x41c, 1);
        m.put(0x300, 2 | 1 << 2 | 1 << 7 | 1 << 8 | 1 << 10);
        if (!run(pick(copiers_, which), std::move(m.words), 0x300)) return false;
    }
    return true;
}

void VideoEngines::probe(Compute &c) {
    for (Engines *all : {&copiers_, &decoders_, &encoders_})
        for (size_t i = 0; i < all->size(); ++i) {
            Engine &e = *(*all)[i];
            const bool ok = run(e, {}, all == &copiers_ ? 0x300 : 0x304);
            const uint32_t get = bus_.bar1_rd32(e.channel.userd + WF_NV_GP_GET), put = bus_.bar1_rd32(e.channel.userd + WF_NV_GP_PUT);
            char text[120];
            snprintf(text, sizeof text, "%s %zu %s (ring read up to %u of %u)", e.name, i, ok ? "answers" : "DOESN'T ANSWER", get, put);
            bus_.log(text);
            c.watch(ok ? 0 : 300000);
            check(c);
        }
}

size_t VideoEngines::check(Compute &c) {
    const auto ids = c.take_lost_units();
    size_t lost = 0;
    for (Engines *all : {&copiers_, &decoders_, &encoders_})
        for (auto &e : *all) {
            if (std::find(ids.begin(), ids.end(), e->channel.handle) != ids.end()) e->lost = true;
            lost += e->lost;
        }
    return lost;
}

// ---------------------------------------------------------------------------
// Sessions
// ---------------------------------------------------------------------------
VideoSession::~VideoSession() {
    if (host_.address) memory_.release(host_);
    if (vram_.address) memory_.release(vram_);
}
bool VideoSession::take(uint64_t host, uint64_t vram) {
    if (!memory_.allocate(host, true, host_) || !memory_.allocate((vram + 8191) & ~4095ull, false, vram_)) return false;
    engines_.sync(host_.cpu, host); // nothing that an earlier owner wrote may land on the engines' work later
    return engines_.clear(which_, vram_.address, (vram + 3) & ~3ull);
}

DecodeSession::DecodeSession(VideoEngines &engines, const VideoMemory &memory, uint32_t which, const vcn::CodedFormat &f)
    : VideoSession(engines, memory, which), f_(f), decoder_(f, engines.blackwell()), out_(f) {
    statusAt_ = video::DecodeLayout::kSetupBytes, bitstreamAt_ = statusAt_ + 0x1000;
    pictureAt_ = bitstreamAt_ + vcn::align(out_.bitstream, 0x1000) + 0x1000; // the engine reads a little further
    const video::DecodeLayout &l = decoder_.layout();
    hostBytes_ = pictureAt_ + vcn::align(l.lumaTiles + l.chromaTiles, 0x1000);
}
bool DecodeSession::open() { return engines_.decoders() && take(hostBytes_, decoder_.layout().total); }

bool DecodeSession::decode(const uint8_t *slices, const vcn::Picture &p, uint8_t *out) {
    problem_.clear();
    if (!p.bytes || p.bytes > out_.bitstream) return problem_ = "no slices", false;
    uint8_t *const h = host_.cpu;
    memcpy(h + bitstreamAt_, slices, p.bytes), memset(h + bitstreamAt_ + p.bytes, 0, 256);
    memset(h + statusAt_, 0, 0x1000);
    auto commands = decoder_.frame({host_.address, host_.address + bitstreamAt_, host_.address + statusAt_, vram_.address}, p, h + bitstreamAt_, h);
    if (commands.empty()) return problem_ = "the picture doesn't fit the stream", false;
    engines_.sync(h, bitstreamAt_ + p.bytes + 256);
    if (!timed([&] { return engines_.decode(which_, std::move(commands)); })) return problem_ = "the decoder doesn't answer", false;
    video::DecodeStatus s;
    engines_.sync(h + statusAt_, sizeof s);
    memcpy(&s, h + statusAt_, sizeof s);
    if (s.error || s.bad) {
        char text[200];
        if (f_.hevc) snprintf(text, sizeof text, "the decoder found errors: 0x%x, %u intra and %u inter blocks, block 0x%x, slice 0x%x, header 0x%x, %u cycles", s.error,
                              s.hevc.frame_status_intra_cnt, s.hevc.frame_status_inter_cnt, s.hevc.error_ctb_pos, s.hevc.error_slice_pos, s.sliceError, s.cycles);
        else snprintf(text, sizeof text, "the decoder found errors: 0x%x, %u blocks good, %u bad", s.error, s.good, s.bad);
        problem_ = text; // the engine hides them as well as it can
    }
    const video::DecodeLayout &l = decoder_.layout();
    const uint64_t from = decoder_.surface(vram_.address, p.slot), to = host_.address + pictureAt_;
    const uint32_t width = f_.width * out_.sample, height = vcn::align(f_.height, 16);
    const auto unpack = [&](uint32_t plane, uint32_t first, uint32_t end) {
        const uint8_t *tiles = h + pictureAt_ + plane * l.lumaTiles + uint64_t(first) * l.pitch;
        uint8_t *rows = out + (uint64_t(plane * height) + first) * out_.pitch;
        if (f_.hevc || !engines_.blackwell()) video::convert_plane<true>(const_cast<uint8_t *>(tiles), l.pitch, rows, out_.pitch, width, end - first);
        else video::rows_of_avc(tiles, l.pitch, rows, out_.pitch, width, end - first, plane);
    };
    const uint64_t before = card_us();
    if (engines_.blackwell()) { // on wide links a copy takes no time to speak of
        if (!timed([&] { return engines_.copy(which_, to, from, l.lumaTiles) && engines_.copy(which_, to + l.lumaTiles, from + l.chroma, l.chromaTiles); }))
            return problem_ = "the copy engine doesn't answer", false;
        engines_.sync(h + pictureAt_, l.lumaTiles + l.chromaTiles);
        for (const uint32_t plane : {0u, 1u}) in_bands(f_.height >> plane, [&](uint32_t first, uint32_t end) { unpack(plane, first, end); });
    } else { // the Pi 5's one lane needs 15 ms for a 4K picture: meanwhile what has arrived is unpacked
        constexpr uint32_t kLines = 256;
        Beside beside;
        for (const uint32_t plane : {0u, 1u})
            for (uint32_t first = 0, lines = f_.height >> plane; first < lines; first += kLines) {
                const uint32_t end = std::min(first + kLines, lines);
                const uint64_t at = uint64_t(first) * l.pitch, bytes = uint64_t(vcn::align(end - first, 16)) * l.pitch, start = plane * l.lumaTiles + at;
                if (!timed([&] { return engines_.copy(which_, to + start, from + plane * l.chroma + at, uint32_t(bytes)); }))
                    return problem_ = "the copy engine doesn't answer", false;
                beside.add([&unpack, this, tiles = h + pictureAt_ + start, plane, first, end, bytes] {
                    engines_.sync(tiles, bytes);
                    unpack(plane, first, end);
                });
            }
    }
    copy_ += card_us() - before;
    return true;
}

EncodeSession::EncodeSession(VideoEngines &engines, const VideoMemory &memory, uint32_t which, const vcn::Format &f)
    : VideoSession(engines, memory, which), f_(f), encoder_(f, engines.encoder_class()), in_(f) {
    using L = video::EncodeLayout;
    statusAt_ = L::kSetupBytes, rateAt_ = statusAt_ + L::kStatusBytes, inputAt_ = rateAt_ + 2 * L::kRateBytes;
    bitstreamAt_ = input_at(kInputs), hostBytes_ = bitstreamAt_ + encoder_.layout().bitstream;
}
bool EncodeSession::open() {
    if (!engines_.encoders() || !take(hostBytes_, encoder_.layout().total)) return false;
    memset(host_.cpu, 0, bitstreamAt_);
    encoder_.begin(host_.cpu + rateAt_);
    engines_.sync(host_.cpu, bitstreamAt_);
    return true;
}

void EncodeSession::prepare(uint32_t input, const uint8_t *picture) {
    const video::EncodeLayout &l = encoder_.layout();
    uint8_t *const to = host_.cpu + input_at(input);
    // Whole blocks of 16 pixels and lines: the edge goes on to their end
    const uint32_t width = f_.width, height = f_.height, wide = vcn::align(width, 16);
    const auto plane = [&](uint8_t *tiles, const uint8_t *rows, uint32_t lines, uint32_t want, uint32_t step) {
        in_bands(lines, [&](uint32_t first, uint32_t end) {
            video::convert_plane<false>(tiles + uint64_t(first) * l.pitch, l.pitch, const_cast<uint8_t *>(rows) + uint64_t(first) * in_.pitch, in_.pitch, width, end - first);
        });
        for (uint32_t y = 0; y < want; ++y)
            for (uint32_t x = y < lines ? width : 0; x < wide; ++x) {
                const uint32_t fromX = x < width ? x : width - step + x % step, fromY = std::min(y, lines - 1);
                tiles[video::tiled_offset(x, y, l.pitch)] = rows[uint64_t(fromY) * in_.pitch + fromX];
            }
    };
    plane(to, picture, height, vcn::align(height, 16), 1);
    plane(to + l.luma, picture + uint64_t(in_.pitch) * in_.height, height / 2, vcn::align(height, 16) / 2, 2);
}

uint32_t EncodeSession::encode_input(uint32_t input, bool key, uint8_t *out, bool &isKey) {
    problem_.clear();
    uint8_t *const h = host_.cpu;
    if (key) encoder_.force_key();
    isKey = encoder_.next_is_key();
    memset(h + statusAt_, 0, 256);
    const uint64_t a = host_.address;
    auto commands = encoder_.frame({a, a + input_at(input), a + bitstreamAt_, a + statusAt_, vram_.address, a + rateAt_}, h);
    engines_.sync(h, video::EncodeLayout::kSetupBytes + 256); // not `rate`, which is the engine's
    engines_.sync(h + input_at(input), encoder_.layout().input);
    if (!timed([&] { return engines_.encode(which_, std::move(commands)); }))
        return problem_ = "the encoder doesn't answer", 0;
    video::nvenc_pic_stat_s s;
    engines_.sync(h + statusAt_, sizeof s);
    memcpy(&s, h + statusAt_, sizeof s);
    const auto r = encoder_.result(s);
    if (!r.bytes || r.bytes > in_.bitstream) {
        char text[120];
        snprintf(text, sizeof text, "the encoder made no picture: errors 0x%x and 0x%x, %u bits", uint32_t(s.error_status), uint32_t(s.ucode_error_status), s.total_bit_count);
        return problem_ = text, 0;
    }
    engines_.sync(h + bitstreamAt_ + r.offset, r.bytes);
    memcpy(out, h + bitstreamAt_ + r.offset, r.bytes);
    return r.bytes;
}

} // namespace windfall::nvidia
