#!/bin/bash
# SPDX-License-Identifier: MIT
# Makes ray_shapes.inc, the LLVM text of ray_shapes.c that air_rays_nv.cpp puts into kernels. To be run after a change to ray_shapes.c or
# rays_nvidia.h; needs clang 17 or later.
set -euo pipefail
cd "$(dirname "$0")"
"${CLANG:-clang}" -target aarch64-none-elf -std=gnu11 -O2 -fno-vectorize -fno-slp-vectorize -fno-unroll-loops -fno-math-errno -ffp-contract=off -fno-builtin \
    -ffreestanding -Wall -I../include -S -emit-llvm ray_shapes.c -o - |
    sed -E '/^(source_filename|target|;|attributes|!)/d; s/ #[0-9]+//g; s/, ![a-z.]+ ![0-9]+//g; s/(dso_local|hidden|local_unnamed_addr) //g; s/ (dso_local|hidden|local_unnamed_addr)$//; s/captures\([^)]*\) //g; s/^define /define internal /; /^$/d' |
    { echo '/* Made by ray_shapes.sh from ray_shapes.c */'; sed 's/\\/\\\\/g; s/"/\\"/g; s/^/"/; s/$/\\n"/'; } > ray_shapes.inc
