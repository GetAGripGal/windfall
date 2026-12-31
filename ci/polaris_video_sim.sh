#!/bin/sh
# SPDX-License-Identifier: MIT
# Builds and runs polaris_video_sim: the video blocks of a Polaris card, simulated, and the video service. No firmware or hardware needed.
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
mkdir -p "$root/build"
"$root/ci/compile.sh" "$root/build/polaris_video_sim" -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$root/amdgpu" -I"$root/include" \
    -pthread -- "$root/amdgpu/gfx8.cpp" "$root/amdgpu/video_server.cpp" "$root/amdgpu/polaris_video_sim.cpp"
"$root/build/polaris_video_sim" "$dir"
if command -v ffmpeg >/dev/null; then
    for s in polaris7 polaris13; do
        ffmpeg -v error -xerror -i "$dir/$s.h264" -f rawvideo -pix_fmt nv12 -y "$dir/decoded.nv12"
        cmp "$dir/decoded.nv12" "$dir/$s.nv12"
    done
    ffmpeg -v trace -i "$dir/polaris11.hevc" -c copy -bsf:v trace_headers -f null - >"$dir/log" 2>&1
    grep -q "slice_qp_delta" "$dir/log"
    if grep "Failed to read" "$dir/log"; then exit 1; fi
    echo "ffmpeg reads the streams"
fi
