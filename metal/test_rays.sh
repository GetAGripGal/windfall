#!/bin/bash
# SPDX-License-Identifier: MIT
# Ray tracing for Nvidia cards and RDNA4 without a card (test_rays.c), after aco/build.sh, on an x86 machine: Metal's kernels go through the
# compiler, and what it makes of them (before it's code for the card) is compiled for the CPU.
# Usage: LLVM_CONFIG=llvm-config-21 metal/test_rays.sh [SEED [ROUNDS]]
# clang (CLANG=) is needed as well, for its vectors.
#   CARDS="nvidia rdna4": which of them; Nvidia needs a compiler built with NAK
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ACO="${WINDFALL_ACO_BUILD:-$HERE/../build/windfall-aco}/windfall-aco"
BIN="$("${LLVM_CONFIG:-llvm-config}" --bindir)"
OUT="$(mktemp -d)"
[ -n "${KEEP:-}" ] && echo "$OUT" || trap 'rm -rf "$OUT"' EXIT
"$BIN/llvm-as" "$HERE/../renderer/test/app_rays.ll" -o "$OUT/rays.air"
awk -v out="$OUT/" '/^;;; /{name=$2; f=out name ".ll"; printf "%s", head > f; next} !name{head = head $0 "\n"; next} {print > f}' "$HERE/../renderer/test/app_tables.ll"
for f in judged even ball; do "$BIN/llvm-as" "$OUT/$f.ll" -o "$OUT/$f.air"; done
"$BIN/llvm-as" "$HERE/../renderer/test/app_motion.ll" -o "$OUT/motion.air"
link() { for f in "$@"; do printf ' --link %s=%s' "$f" "$OUT/motion.air"; done; }
"${CLANG:-clang}" -std=gnu11 -O2 -Wall -Wno-psabi -Wno-unused-function -I"$HERE/../include" "$HERE/test_shapes.c" -o "$OUT/test_shapes" -lm
"$OUT/test_shapes" "${1:-1}"
for card in ${CARDS:-nvidia rdna4}; do
    # code for both of Nvidia's generations; the changed kernels are the same
    [ $card = nvidia ] && gfxs="sm86 sm120" || gfxs=12
    at="$OUT/$card"
    mkdir -p "$at/post"
    for gfx in $gfxs; do
        for k in closest settings; do MFCS_DUMP_AIR_POST="$at/post" "$ACO" --air "$OUT/rays.air" --kernel $k --gfx $gfx -o "$at/$k.paco"; done
        MFCS_DUMP_AIR_POST="$at/post" "$ACO" --air "$OUT/judged.air" --kernel judged --link "even=$OUT/even.air" --link "ball=$OUT/ball.air" --gfx $gfx -o "$at/judged.paco"
        MFCS_DUMP_AIR_POST="$at/post" "$ACO" --air "$OUT/motion.air" --kernel curves $(link still_triangle still_curve) --gfx $gfx -o "$at/curves.paco"
        MFCS_DUMP_AIR_POST="$at/post" "$ACO" --air "$OUT/motion.air" --kernel moving $(link moving_triangle moving_curve moving_ball) --gfx $gfx -o "$at/moving.paco"
    done
    for k in closest settings judged curves moving; do
        f="$(ls "$at"/post/*"$k"* | head -1)"
        "$BIN/llvm-dis" "$f" -o - 2>/dev/null > "$at/$k.x.ll" || cp "$f" "$at/$k.x.ll"
        sed -i '/^target triple/d; /^target datalayout/d' "$at/$k.x.ll"
        "$BIN/llc" -O2 -relocation-model=pic -mtriple="$(uname -m)-linux-gnu" -filetype=obj "$at/$k.x.ll" -o "$at/$k.o"
    done
    "${CLANG:-clang}" -std=gnu11 -O2 -g -Wall -Wno-unused-function -Wno-psabi -I"$HERE/../include" -I"$HERE/../renderer/metal" -I"$HERE/../renderer/test" "$HERE/test_rays.c" "$at"/*.o -o "$at/test_rays" -lm -lpthread
    if [ $card = nvidia ]; then "$at/test_rays" "${1:-1}" "${2:-12}"; else
        for entries in 16 3; do "$at/test_rays" "${1:-1}" "${2:-12}" $entries; done
    fi
done
