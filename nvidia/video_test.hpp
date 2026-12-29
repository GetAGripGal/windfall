// SPDX-License-Identifier: MIT
#pragma once
// Tests of the video engines, for `windfall-nvidia video-test` and the simulated card
#include "video.hpp"

namespace windfall::nvidia {

// Memory for one session after another: all of it is free again once the last piece is released
class VideoArena : public VideoMemory {
public:
    VideoArena(uint64_t hostAddress, uint8_t *hostCpu, uint64_t hostBytes, uint64_t vramAddress, uint64_t vramBytes);

private:
    std::mutex mutex_; // streams come and go on threads of their own
    uint64_t hostTaken_ = 0, vramTaken_ = 0, pieces_ = 0;
};

// Encodes a moving picture as H.264 and HEVC and decodes the result; then decodes `files`, each to FILE.yuv in the order of showing.
// With `out` the coded streams stay in that directory. Returns how many went wrong.
uint32_t test_video(Bus &bus, Compute &compute, VideoEngines &engines, const VideoMemory &memory, const std::string &out,
                    const std::vector<std::string> &files, const std::function<bool()> &stop);

} // namespace windfall::nvidia
