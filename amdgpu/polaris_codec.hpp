// SPDX-License-Identifier: MIT
#pragma once
// What the video blocks of Polaris (RX 400 and 500) are told: VCE 3.4 encodes H.264, UVD 6.3 encodes HEVC and decodes both.
// Portable, without any access to a card. The commands and structures follow Mesa 25.3's radeon_vce.c, radeon_uvd_enc.c,
// radeon_uvd.c and ac_uvd_dec.h (MIT, Copyright Advanced Micro Devices, Inc.).
#include "vcn_decode.hpp"

namespace windfall::polaris {

using vcn::align;

constexpr bool usable(const vcn::Format &f) { return vcn::usable(f) && f.width <= 4096 && f.height <= 2304; }
constexpr bool usable(const vcn::CodedFormat &f) { return vcn::usable(f) && f.width <= 4096 && f.height <= 4096 && f.slots <= 17; }

// H.264. The firmware writes the slice headers.
class AvcEncoder final : public vcn::Encoder {
public:
    // twoPipes: Polaris 10 has two, which need room for the rows between them
    AvcEncoder(const vcn::Format &f, uint32_t handle, bool twoPipes) : Encoder(f, 0), handle_(handle), twoPipes_(twoPipes) {
        l_.recLuma = l_.recPitch * l_.height, l_.recChroma = l_.recLuma / 2;
        l_.references = align(first() + 2 * (l_.recPitch * align(l_.height, 32) * 3 / 2), 4096);
    }
    std::vector<uint32_t> begin(const Buffers &b) override {
        session();
        task(0, 0);
        put(0x01000001, {0, f_.profile, vcn::h264_level(f_), 0, l_.width, l_.height, l_.pitch, l_.pitch, l_.height / 8, 0x01000201, 0, 0, 0, 0});
        const uint32_t peak = std::max(f_.peak, f_.bitrate);
        const auto each = [&](uint32_t rate) { return uint32_t(uint64_t(rate) * f_.fpsDen / f_.fpsNum); };
        const uint64_t rest = uint64_t(peak) * f_.fpsDen % f_.fpsNum;
        const uint32_t method = !f_.bitrate ? 0 : f_.peak > f_.bitrate ? 4 : 3; // PIPE_H2645_ENC_RATE_CONTROL_METHOD_*
        put(0x04000005, {method, f_.bitrate, peak, f_.fpsNum, group(), f_.qp, std::min(f_.qp + 2, 51u), std::min(f_.qp + 4, 51u),
                         f_.vbvBits ? f_.vbvBits : peak, f_.fpsDen, 64, 0, 0, each(f_.bitrate), each(peak), uint32_t((rest << 32) / f_.fpsNum),
                         0, 51, 0, 0, 0, 0, 0, 0, 0, 0});
        put(0x04000001, {3});
        // The search for motion: how far, and which sizes of blocks
        // The widest search makes a 4K picture take twice as long, for 0.03 dB
        const bool best = f_.preset >= 2 && f_.width * f_.height <= 1920 * 1088, fast = !f_.preset;
        const uint32_t range = best ? 36 : 16;
        put(0x04000007, {1, 1, 1, 0, best, 2, range, range, range, range, 0, 0, best, best ? 0u : fast ? 254u : 120u, 0, 0, !best && !fast,
                         !best && !fast, 4, 4, 0, 0, 0, 0});
        put(0x04000008, std::vector<uint32_t>(17));
        const bool cabac = f_.profile != 66;
        put(0x04000002, {0, cabac, 0, 0, 0, 0, 0, (l_.width - f_.width) / 2, 0, (l_.height - f_.height) / 2, l_.width / 16 * (l_.height / 16),
                         0, 0, 0, 0, vcn::kPocBits - 4, 0, 0, f_.profile == 66 ? 0xc0u : f_.profile == 77 ? 0x40u : 0, 0, 0, 1, 1, 1, 1, 1, 0});
        feedback(b);
        return std::move(ib_);
    }
    std::vector<uint32_t> frame(const Buffers &b) override {
        const bool key = next_is_key();
        if (key) sinceKey_ = 0, force_ = false, idr_ += frames_ != 0;
        session();
        task(3, 0);
        put(0x05000001, {hi(b.references), lo(b.references)});
        const uint64_t out = b.bitstream + b.offset;
        put(0x05000004, {hi(out), lo(out), l_.bitstream - b.offset});
        if (twoPipes_) {
            std::vector<uint32_t> rows(16, kRowBytes);
            for (uint32_t i = 0; i < 8; ++i) rows[i] = i * kRowBytes;
            put(0x05000002, rows);
        }
        const uint64_t chroma = b.input + uint64_t(l_.pitch) * l_.height;
        const uint32_t number = sinceKey_ % 128, poc = sinceKey_ * 2;
        std::vector<uint32_t> p = {0, 0, l_.bitstream - b.offset, 0, 0, 0, 0, hi(b.input), lo(b.input), hi(chroma), lo(chroma), l_.height,
                                   l_.pitch, l_.pitch, twoPipes_ ? 0 : 1u << 16, 0, key ? 3u : 0u, key, idr_ & 1, 0, 1, 0, 0, 0, 0};
        p.resize(p.size() + 4 * 2 + 4 * 3 + 4 * 2); // the usual list of references, the usual marking
        if (key) p.insert(p.end(), {0, 0, 0, 0, ~0u, ~0u});
        else p.insert(p.end(), {0, sinceKey_ == 1 ? 3u : 0u, (sinceKey_ - 1) % 128, poc - 2, luma(sinceKey_ - 1), luma(sinceKey_ - 1) + l_.recLuma});
        for (int i = 0; i < 2; ++i) p.insert(p.end(), {0, 0, 0, 0, ~0u, ~0u}); // no second one, and none for B pictures
        const uint32_t left = group() - sinceKey_ % group() - key;
        p.insert(p.end(), {luma(sinceKey_), luma(sinceKey_) + l_.recLuma, 0, 0, 0, 0, 0, sinceKey_, number, poc, key, left, 0, 0, 0});
        p.resize(p.size() + 10); // no adaptive quantization
        put(0x03000001, p);
        feedback(b);
        ++frames_, ++sinceKey_;
        return std::move(ib_);
    }
    std::vector<uint32_t> end(const Buffers &b) override {
        session();
        task(1, 0);
        feedback(b);
        op(0x02000001);
        return std::move(ib_);
    }
    uint32_t coded_bytes(const Feedback &dword) const override { return dword(1) ? dword(4) - dword(9) : 0; }
    std::vector<uint8_t> parameters() const override { return vcn::headers(f_, true); }

private:
    static constexpr uint32_t kRowBytes = 4096 * 16 * 5 / 2; // RVCE_MAX_BITSTREAM_OUTPUT_ROW_SIZE
    uint32_t first() const { return twoPipes_ ? 8 * kRowBytes : 0; }
    uint32_t luma(uint32_t picture) const { return first() + (picture & 1) * (l_.recLuma + l_.recChroma); }
    uint32_t group() const { return f_.keyInterval ? f_.keyInterval : 240; } // for the rate control
    void session() { ib_.clear(), put(1, {handle_}); }
    void task(uint32_t what, uint32_t index) { put(2, {~0u, what, 0, 0, index, 0}); }
    void feedback(const Buffers &b) { put(0x05000005, {hi(b.feedback), lo(b.feedback), 1}); }

    uint32_t handle_;
    bool twoPipes_;
};

// HEVC. As VCN's encoder, an earlier version of its packages.
class HevcEncoder final : public vcn::Encoder {
public:
    explicit HevcEncoder(const vcn::Format &f) : Encoder(f, 0) {}
    std::vector<uint32_t> begin(const Buffers &b) override {
        start(b, 0);
        op(kInitialize);
        put(3, {l_.width, l_.height, l_.width - f_.width, l_.height - f_.height, 0, 0});
        const uint32_t blocks = l_.width / 64 * (align(l_.height, 64) / 64);
        put(6, {0, blocks, blocks});
        put(7, {0, 0, 0, 0, 0, 1, 1});
        put(0xe, {0, 0, 0, 0, 0, 0});
        put(4, {1, 1});
        put(8, {rate_control(), 64});
        put(0xd, {0, 0, 0});
        const uint32_t peak = std::max(f_.peak, f_.bitrate);
        const auto each = [&](uint32_t rate) { return uint32_t(uint64_t(rate) * f_.fpsDen / f_.fpsNum); };
        const uint64_t rest = uint64_t(peak) * f_.fpsDen % f_.fpsNum;
        put(5, {0});
        put(9, {f_.bitrate, peak, f_.fpsNum, f_.fpsDen, f_.vbvBits ? f_.vbvBits : peak, each(f_.bitrate), each(peak), uint32_t((rest << 32) / f_.fpsNum)});
        put(5, {0});
        put(0xa, {f_.qp, 0, 51, 0, 0, 0, 0});
        op(kInitRc), op(kInitRcVbv);
        return finish();
    }
    std::vector<uint32_t> frame(const Buffers &b) override {
        const bool key = next_is_key();
        if (key) sinceKey_ = 0, force_ = false;
        start(b, 1);
        put(5, {0});
        put(0xb, slice(key));
        const uint64_t chroma = b.input + uint64_t(l_.pitch) * l_.height;
        const uint32_t now = sinceKey_ & 1;
        put(0xc, {key ? 2u : 1u, l_.bitstream - b.offset, hi(b.input), lo(b.input), hi(chroma), lo(chroma), l_.pitch, l_.pitch, 0, 0, key ? ~0u : now ^ 1, now});
        std::vector<uint32_t> p = {hi(b.references), lo(b.references), 0, 0, l_.recPitch, l_.recPitch, 2};
        for (uint32_t i = 0; i < 2; ++i) p.insert(p.end(), {i * (l_.recLuma + l_.recChroma), i * (l_.recLuma + l_.recChroma) + l_.recLuma});
        p.resize(7 + 2 * vcn::kPictures + 2 + 2 * vcn::kPictures + 2); // no first pass
        put(0x10, p);
        put(0x11, {0, hi(b.bitstream), lo(b.bitstream), l_.bitstream, b.offset});
        put(0x12, {0, hi(b.feedback), lo(b.feedback), 16, 40});
        put(0xf, {0, 0, 1});
        op(kPreset + std::min(f_.preset, 2u));
        op(kEncode);
        ++frames_, ++sinceKey_;
        return finish();
    }
    std::vector<uint32_t> end(const Buffers &b) override {
        start(b, 0);
        op(kClose);
        return finish();
    }
    uint32_t coded_bytes(const Feedback &dword) const override { return dword(3) ? 0 : dword(6); }
    std::vector<uint8_t> parameters() const override { return vcn::headers(f_, true); }

private:
    static constexpr uint32_t kInitialize = 0x08000001, kClose = 0x08000002, kEncode = 0x08000003, kInitRc = 0x08000004, kInitRcVbv = 0x08000005,
                              kPreset = 0x08000006;
    void start(const Buffers &b, uint32_t feedbacks) {
        ib_.clear();
        put(1, {0, 1u << 16 | 1, hi(b.session), lo(b.session)});
        task_ = ib_.size();
        put(2, {0, ++taskId_, feedbacks});
    }
    std::vector<uint32_t> finish() {
        ib_[task_ + 2] = uint32_t(ib_.size() - task_) * 4;
        while (ib_.size() % 16) ib_.push_back(0x80000000);
        return std::move(ib_);
    }
    std::vector<uint32_t> slice(bool key) const {
        Template t;
        t.copies = 2;
        vcn::Bits nal, a, c;
        nal.u((key ? 19u : 1u) << 9 | 1, 16), t.copy(nal); // IDR_W_RADL, TRAIL_R
        t.gap(3);                                          // first_slice_segment_in_pic_flag
        if (key) a.u(0, 1);
        a.ue(0), t.copy(a);
        t.gap(4), t.gap(1); // the segment's address; what follows isn't in a dependent segment
        c.ue(key ? 2 : 1);
        if (!key) c.u(sinceKey_, vcn::kPocBits), c.u(1, 1), c.u(0, 1), c.u(0, 1), c.ue(0); // the one reference; cabac_init_flag; five merge candidates
        t.copy(c);
        t.gap(5); // slice_qp_delta
        return t.payload();
    }
};

// H.264 and HEVC. The firmware keeps the references in one buffer, in its own order.
class Decoder final : public vcn::Decoder {
public:
    Decoder(const vcn::CodedFormat &f, uint32_t handle) : vcn::Decoder(f, handle) {
        const uint32_t width = align(f.width, 16), height = align(f.height, 16), blocks = width / 16 * (height / 16);
        if (f.hevc) {
            const uint32_t pictures = std::max(f.slots, f.width * f.height >= 4096 * 2000 ? 8u : 17u);
            l_.reference = align(width * height / 4 * (f.bits > 8 ? 9 : 6), 256), l_.references = uint64_t(l_.reference) * pictures;
        } else { // as many as level 5.1 may have
            const uint32_t pictures = std::max(std::min(17u, 184320 / blocks + 1), f.slots);
            l_.reference = align(width * height * 3 / 2, 1024), l_.references = uint64_t(l_.reference) * pictures;
        }
        l_.references = (l_.references + 4095) & ~4095ull;
    }
    std::vector<uint32_t> begin(const Buffers &b, std::vector<uint32_t> &message) const override {
        head(message, 0);
        message[4] = codec(), message[7] = f_.width, message[8] = f_.height;
        return only_message(b);
    }
    std::vector<uint32_t> end(const Buffers &b, std::vector<uint32_t> &message) const override {
        head(message, 2);
        return only_message(b);
    }
    std::vector<uint32_t> frame(const Buffers &b, const vcn::Picture &p, std::vector<uint32_t> &message) const override {
        if (p.slot >= f_.slots || !p.bytes || p.bytes > l_.bitstream || p.bytes % 128) return {};
        if (f_.hevc) {
            if (p.hevc.slot != p.slot || p.slot >= 16) return {};
            for (const uint8_t slot : p.hevc.slots)
                if (slot != 0x7f && slot >= std::min(f_.slots, 16u)) return {};
        }
        head(message, 1);
        message[3] = ++pictures_;
        uint32_t *d = &message[4]; // ruvd_msg.body.decode
        d[0] = codec(), d[1] = 1, d[2] = f_.width, d[3] = f_.height;
        d[5] = uint32_t(l_.references), d[7] = l_.context;
        d[9] = align(f_.width, 16);
        d[18] = p.bytes;
        const uint32_t chroma = l_.pitch * align(f_.height, 16);
        d[24] = l_.pitch / l_.sample; // linear
        d[30] = d[31] = chroma;
        d[34] = d[24] / 2;
        uint32_t *c = d + 52;
        auto *lists = reinterpret_cast<uint8_t *>(message.data()) + kListsAt;
        if (f_.hevc) { // what follows in these messages is VCN's
            memcpy(c, &p.hevc, offsetof(vcn::HevcMessage, setBits));
            memcpy(lists, &p.lists, sizeof p.lists);
        } else {
            memcpy(c, &p.avc, offsetof(vcn::AvcMessage, slot));
            memcpy(lists, p.lists.small, 6 * 16), memcpy(lists + 6 * 16, p.lists.medium, 2 * 64);
            memcpy(reinterpret_cast<uint8_t *>(c) + offsetof(vcn::AvcMessage, unusedLists), lists, sizeof p.avc.unusedLists);
            c[offsetof(vcn::AvcMessage, slot) / 4] = p.avc.frameNum;
        }
        d[820] = 1; // extension_support
        message[kFeedbackAt / 4] = kFeedbackBytes;

        std::vector<uint32_t> ib;
        command(ib, 5, b.session), command(ib, 0, b.message), command(ib, 1, b.references), command(ib, 0x206, b.context);
        command(ib, 0x100, b.bitstream), command(ib, 2, b.output), command(ib, 3, b.message + kFeedbackAt), command(ib, 0x204, b.message + kListsAt);
        ib.insert(ib.end(), {kEngineControl, 1});
        return pad(ib);
    }

private:
    static constexpr uint32_t kMessageBytes = 0xde4, kFeedbackAt = 0x1000, kFeedbackBytes = 2048, kListsAt = kFeedbackAt + kFeedbackBytes;
    static constexpr uint32_t kCommand = 0x3bc3, kData0 = 0x3bc4, kData1 = 0x3bc5, kEngineControl = 0x3bc6; // UVD_GPCOM_VCPU_*, UVD_ENGINE_CNTL
    static_assert(kListsAt + sizeof(vcn::ScalingLists) <= vcn::kCodedMessageBytes && sizeof(vcn::ScalingLists) == 992);

    void head(std::vector<uint32_t> &message, uint32_t what) const {
        message.assign(vcn::kCodedMessageBytes / 4, 0);
        message[0] = kMessageBytes, message[1] = what, message[2] = handle_;
    }
    static void command(std::vector<uint32_t> &ib, uint32_t what, uint64_t at) { // type 0 packets: a register and its value
        ib.insert(ib.end(), {kData0, uint32_t(at), kData1, uint32_t(at >> 32), kCommand, what << 1});
    }
    static std::vector<uint32_t> pad(std::vector<uint32_t> &ib) {
        while (ib.size() % 16) ib.push_back(0x80000000);
        return std::move(ib);
    }
    static std::vector<uint32_t> only_message(const Buffers &b) {
        std::vector<uint32_t> ib;
        command(ib, 5, b.session), command(ib, 0, b.message);
        return pad(ib);
    }
    mutable uint32_t pictures_ = 0;
};

} // namespace windfall::polaris
