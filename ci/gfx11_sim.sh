#!/bin/sh
# SPDX-License-Identifier: MIT
# Builds and runs gfx11_sim: the Navi 32 bring-up code against a simulated card. No firmware or hardware needed.
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
linux="${WINDFALL_LINUX_PM:-$root/build/linux-pm-v6.18}"
"$root/amdgpu/pm/fetch.sh" "$linux"
amd="$linux/drivers/gpu/drm/amd"
fw=$(mktemp -d)
trap 'rm -rf "$fw"' EXIT
mkdir -p "$root/build"
"$root/ci/compile.sh" "$root/build/gfx11_sim" -DWINDFALL_SIM_CLOCK -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$root/amdgpu" -I"$root/displays" -I"$root/include" \
    -isystem "$amd/include" -isystem "$amd" -pthread -- "$root"/displays/*.cpp "$root/amdgpu/gfx11.cpp" "$root/amdgpu/gfx11_sim.cpp" "$root/amdgpu/video_server.cpp"
"$root/build/gfx11_sim" "$fw"
"$root/ci/check_streams.sh" "$fw"
