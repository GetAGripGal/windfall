// SPDX-License-Identifier: MIT
#pragma once
// Shares the card's video encoders and decoders between programs (video/protocol.hpp), on threads of its own.
#include "video.hpp"

#include <list>
#include <mutex>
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
    struct Door {
        std::string path;
        int fd;
    };
    void listen();
    bool open_door(const std::string &path);
    void close_doors();
    void stream(int fd);
    void encode(int fd, const vcn::Format &format);
    void decode(int fd, const vcn::CodedFormat &format);

    VideoEngines &engines_;
    const VideoMemory &memory_;
    std::mutex doorMutex_;
    std::vector<Door> doors_; // where it listens; the first is the service's own, others are in the containers of sandboxed apps
    std::atomic<bool> quit_{false};
    std::atomic<uint32_t> streams_{0}; // so far: which engines the next one takes
    std::list<Peer> peers_;
    std::thread thread_;
};

} // namespace windfall::nvidia
