// SPDX-License-Identifier: MIT
#pragma once
// The card's video engines at work: NVDEC and NVENC, and a copy engine that brings decoded pictures out of VRAM. nvdec.hpp and
// nvenc.hpp say what the engines are told; the channels come from compute.hpp.
#include "compute.hpp"
#include "nvdec.hpp"
#include "nvenc.hpp"

#include <atomic>
#include <functional>
#include <mutex>

namespace windfall::nvidia {

// The engines, and how many of each the card gave us. Make one between Compute::start() and share(); use it from any thread after share().
class VideoEngines {
public:
    VideoEngines(Compute &compute, Bus &bus);
    size_t decoders() const { return copiers_.empty() ? 0 : decoders_.size(); } // without a copy engine nothing gets out, or cleared
    size_t encoders() const { return copiers_.empty() ? 0 : encoders_.size(); }
    size_t copiers() const { return copiers_.size(); }
    // Whether each engine's channel does as much as a fence; says so in the log. Those that don't aren't used
    void probe(Compute &compute);

    // Each waits until the engine is done; false: it isn't, or the firmware took the channel off the card. `which`: any number
    bool decode(uint32_t which, std::vector<uint32_t> commands) { return run(pick(decoders_, which), std::move(commands), 0x304); }
    bool encode(uint32_t which, std::vector<uint32_t> commands) { return run(pick(encoders_, which), std::move(commands), 0x304); }
    bool copy(uint32_t which, uint64_t to, uint64_t from, uint32_t bytes);
    bool clear(uint32_t which, uint64_t at, uint64_t bytes); // multiples of 4

    // After Compute::watch(), on its thread: takes note of channels that are off the card. How many are, of all
    size_t check(Compute &compute);
    uint64_t now_us() { return bus_.now_us(); }
    uint64_t busy_us() const { return busy_; } // how long callers have waited for the engines, all together
    bool blackwell() const { return blackwell_; }
    uint32_t encoder_class() const { return encoders_.empty() ? 0 : encoders_[0]->channel.cls; }
    // Between the CPU's caches and host memory that the engines use: after writing there, and before reading what they wrote
    void sync(const void *p, size_t size) { bus_.sync(p, size); }
    bool works() const; // a stream needs one of each kind that is still there

private:
    struct Engine {
        Compute::UnitChannel channel;
        std::mutex mutex;
        std::atomic<bool> lost{false};
        volatile uint32_t *fence = nullptr;
        const char *name = "";
        uint64_t fenceAddress = 0;
        uint32_t value = 0;
        bool begun = false;
    };
    using Engines = std::vector<std::unique_ptr<Engine>>;
    static Engine &pick(const Engines &engines, uint32_t which); // another one if that one is lost: the sessions' state is in memory
    bool run(Engine &engine, std::vector<uint32_t> commands, uint32_t release);

    Bus &bus_;
    const bool blackwell_;
    std::atomic<uint64_t> busy_{0};
    Compute::Buffer fences_;
    Engines decoders_, encoders_, copiers_;
};

// Whether video asks for the card's fastest state. The firmware doesn't count the video engines' work for much, so decoding alone ran
// at half speed. A stream in its own time needs little of the engines and leaves the clocks alone.
class VideoClocks {
public:
    // busy for so many percent of the time, looked at every `every` us
    explicit VideoClocks(uint32_t begin = 35, uint32_t stay = 15, uint32_t every = 250000) : begin_(begin), stay_(stay), every_(every) {}
    bool fast(uint64_t now, uint64_t busy) { // both in us; call it a few times a second
        if (now - since_ < every_) return fast_;
        const uint64_t part = (busy - busy_) * 100 / (now - since_);
        since_ = now, busy_ = busy;
        if (part >= begin_) fast_ = true, idle_ = 0;
        else if (part >= stay_) idle_ = 0;
        else if (++idle_ >= 2000000 / every_) fast_ = false; // two seconds or more
        return fast_;
    }

private:
    const uint32_t begin_, stay_, every_;
    uint64_t since_ = 0, busy_ = 0;
    uint32_t idle_ = 0;
    bool fast_ = false;
};

// The clocks for programs that draw frame after frame. The firmware raises them only after 0.3 to 3.4 s, and lowers them again
// within 2 s, so Chess turned its board in the slowest states (RTX A2000). Work in three steps of 50 ms one after the other tells.
class FrameClocks {
public:
    static constexpr uint32_t kEvery = 50000, kQuiet = 40, kLight = 100; // us; steps
    bool due(uint64_t now) const { return now - since_ >= kEvery; }
    // done: Compute::finished(), without the copies of the Mac's frames. busy: the card's own reading in percent, or -1
    bool fast(uint64_t now, uint32_t done, int32_t busy) {
        const bool worked = done != done_;
        since_ = now, done_ = done;
        row_ = worked ? row_ + 1 : 0;
        if (row_ >= 3) quiet_ = 0, frames_ = true;
        else if (++quiet_ >= kQuiet) frames_ = rests_ = false, light_ = 0;
        // Next to nothing to do, like a video in a window: not worth the power, until it pauses
        light_ = frames_ && busy >= 0 && busy < 5 ? light_ + 1 : 0;
        if (light_ >= kLight) rests_ = true;
        return frames_ && !rests_;
    }

private:
    uint64_t since_ = 0;
    uint32_t done_ = 0, row_ = 0, quiet_ = 0, light_ = 0;
    bool frames_ = false, rests_ = false;
};

// Where sessions get their memory from
struct VideoMemory {
    struct Piece {
        uint64_t address = 0; // for the card; a multiple of 4 KiB
        uint8_t *cpu = nullptr; // host memory: for the CPU, with VideoEngines::sync()
        uint64_t handle = 0;
    };
    std::function<bool(uint64_t bytes, bool host, Piece &)> allocate;
    std::function<void(const Piece &)> release;
};

class VideoSession {
public:
    VideoSession(const VideoSession &) = delete;
    virtual ~VideoSession();

    uint64_t card_us() const { return card_; } // how much of its time went to the engines

protected:
    VideoSession(VideoEngines &engines, const VideoMemory &memory, uint32_t which) : engines_(engines), memory_(memory), which_(which) {}
    bool take(uint64_t host, uint64_t vram); // and clears the VRAM
    template <class F> bool timed(F &&work) {
        const uint64_t begin = engines_.now_us();
        const bool ok = work();
        card_ += engines_.now_us() - begin;
        return ok;
    }
    VideoEngines &engines_;
    const VideoMemory &memory_;
    const uint32_t which_;
    VideoMemory::Piece host_, vram_;
    uint64_t card_ = 0;
};

class DecodeSession final : public VideoSession {
public:
    DecodeSession(VideoEngines &engines, const VideoMemory &memory, uint32_t which, const vcn::CodedFormat &format);
    bool open();
    // The slices as video/stream.hpp makes them; the picture comes as vcn::CodedLayout has it
    bool decode(const uint8_t *slices, const vcn::Picture &picture, uint8_t *out);
    const std::string &problem() const { return problem_; } // of the last picture; it can be there although one came out
    const vcn::CodedLayout &layout() const { return out_; }
    uint64_t copy_us() const { return copy_; } // the part of card_us() that brought pictures to the host

private:
    uint64_t copy_ = 0;
    const vcn::CodedFormat f_;
    video::Nvdec decoder_;
    const vcn::CodedLayout out_;
    uint64_t statusAt_, bitstreamAt_, pictureAt_, hostBytes_; // in the host memory, behind the setup
    std::string problem_;
};

class EncodeSession final : public VideoSession {
public:
    EncodeSession(VideoEngines &engines, const VideoMemory &memory, uint32_t which, const vcn::Format &format);
    bool open();
    // `picture`: NV12 as vcn::Layout has it. The slices land in `out`, which has room for vcn::Layout::bitstream bytes; 0: no picture
    uint32_t encode(const uint8_t *picture, bool key, uint8_t *out, bool &isKey) { return prepare(0, picture), encode_input(0, key, out, isKey); }
    // The same in two steps: one thread may prepare the next picture while another one has an earlier one encoded, from another input
    static constexpr uint32_t kInputs = 2;
    void prepare(uint32_t input, const uint8_t *picture);
    uint32_t encode_input(uint32_t input, bool key, uint8_t *out, bool &isKey);
    const std::string &problem() const { return problem_; }
    const vcn::Layout &layout() const { return in_; }

private:
    const vcn::Format f_;
    video::Nvenc encoder_;
    const vcn::Layout in_;
    uint64_t input_at(uint32_t input) const { return inputAt_ + input * encoder_.layout().input; }
    uint64_t statusAt_, rateAt_, inputAt_, bitstreamAt_, hostBytes_;
    std::string problem_;
};

} // namespace windfall::nvidia
