// SPDX-License-Identifier: MIT
#pragma once
// Shares the card's video encoders and decoders between programs (video/protocol.hpp), on threads of its own.
#include "video.hpp"

#include <list>
#include <thread>

namespace windfall::nvidia {

class VideoService {
public:
    VideoService(VideoEngines &engines, const VideoMemory &memory, const char *path); // throws Error if it can't listen there
    ~VideoService();                                                                 // ends all streams

private:
    struct Peer {
        int fd;
        std::atomic<bool> done{false};
        std::thread thread{};
        explicit Peer(int f) : fd(f) {}
    };
    void listen();
    void stream(int fd);
    void encode(int fd, const vcn::Format &format);
    void decode(int fd, const vcn::CodedFormat &format);

    VideoEngines &engines_;
    const VideoMemory &memory_;
    const std::string path_;
    int listener_ = -1;
    std::atomic<bool> quit_{false};
    std::atomic<uint32_t> streams_{0}; // so far: which engines the next one takes
    std::list<Peer> peers_;
    std::thread thread_;
};

} // namespace windfall::nvidia
