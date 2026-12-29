#!/bin/sh
# SPDX-License-Identifier: MIT
# Builds windfall-nvidia, the bring-up tool for Nvidia GA10x cards.
# Usage: nvidia/build.sh [linux|malum|mac] [OUT]
#   linux  for Linux (the default)
#   mac    on a Mac, for a stock Mac with hosts/mac's driver extension
#   malum  for macOS (Malum) from Linux, without Apple's SDK (ZIG=path/to/zig)
set -eu
here=$(cd "$(dirname "$0")" && pwd)
mode=linux
case ${1:-} in linux | malum | mac) mode=$1; shift ;; esac
out=${1:-"$here/../build/windfall-nvidia"}
mkdir -p "$(dirname "$out")"
set -- -std=c++20 -O2 -Wall -Wextra -I"$here/../include" -I"$here/../amdgpu" "$here/gsp.cpp" "$here/compute.cpp" "$here/display.cpp" "$here/screen.cpp" "$here/video.cpp" "$here/video_test.cpp" "$here/video_service.cpp" "$here/shared_test.cpp" "$here/windfall_nvidia.cpp" -o "$out"
if [ "$mode" = malum ]; then
    # No stlur, ldapur and eor3: the Altra lacks them, and Malum emulates them. That panics macOS if one touches the card's memory.
    "${ZIG:?set ZIG to zig}" c++ -target aarch64-macos.15.0 -mcpu=apple_m1-rcpc_immo-sha3 -DWINDFALL_MALUM "$@" "$here/../amdgpu/IOKit.tbd"
elif [ "$mode" = mac ]; then
    xcrun clang++ -arch arm64 -mmacosx-version-min=26.0 -DWINDFALL_MALUM -DWINDFALL_MAC -fobjc-arc "$@" "$here/desktop.cpp" "$here/../amdgpu/desktop_mac.mm" \
        -framework IOKit -framework Foundation -framework CoreGraphics -framework CoreMedia -framework CoreVideo -framework ScreenCaptureKit
else
    ${CXX:-$(command -v clang++ || echo g++)} "$@"
fi
echo "built $out"
