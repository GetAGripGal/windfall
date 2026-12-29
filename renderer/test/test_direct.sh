#!/bin/sh
# SPDX-License-Identifier: MIT
# Frames straight on the card's monitor, both sides, without a card or a Mac (test_direct.cpp)
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
set -- -O1 -g -Wall -I"$here/shim_mach" -I"$here/../../include" -I"$here/../metal/rwa" -I"$here/../../amdgpu" \
    "-DRV_RXD_PATH=\"$out/direct\"" "-DRV_RXD_ACK_PATH=\"$out/ack\""
clang -std=gnu11 -D_GNU_SOURCE "$@" -c "$here/direct_renderer.c" -o "$out/renderer.o"
clang++ -std=c++20 "$@" "$here/test_direct.cpp" "$out/renderer.o" -pthread -o "$out/test"
"$out/test"
