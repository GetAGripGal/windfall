#!/bin/bash
# SPDX-License-Identifier: MIT
# Ray tracing for Nvidia cards without a card (test_rays.c), after aco/build.sh, on an x86 machine: Metal's kernels go through the
# compiler, and what it makes of them (before it's code for the card) is compiled for the CPU.
# Usage: LLVM_CONFIG=llvm-config-21 metal/test_rays.sh [SEED [ROUNDS]]
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ACO="${WINDFALL_ACO_BUILD:-$HERE/../build/windfall-aco}/windfall-aco"
BIN="$("${LLVM_CONFIG:-llvm-config}" --bindir)"
OUT="$(mktemp -d)"
[ -n "${KEEP:-}" ] && echo "$OUT" || trap 'rm -rf "$OUT"' EXIT
"$BIN/llvm-as" "$HERE/../renderer/test/app_rays.ll" -o "$OUT/rays.air"
awk -v out="$OUT/" '/^;;; /{name=$2; f=out name ".ll"; printf "%s", head > f; next} !name{head = head $0 "\n"; next} {print > f}' "$HERE/../renderer/test/app_tables.ll"
for f in judged even ball; do "$BIN/llvm-as" "$OUT/$f.ll" -o "$OUT/$f.air"; done
mkdir "$OUT/post"
for gfx in sm86 sm120; do # code for both generations; the changed kernels are the same
    for k in closest settings; do MFCS_DUMP_AIR_POST="$OUT/post" "$ACO" --air "$OUT/rays.air" --kernel $k --gfx $gfx -o "$OUT/$k.paco"; done
    MFCS_DUMP_AIR_POST="$OUT/post" "$ACO" --air "$OUT/judged.air" --kernel judged --link "even=$OUT/even.air" --link "ball=$OUT/ball.air" --gfx $gfx -o "$OUT/judged.paco"
done
for k in closest settings judged; do
    f="$(ls "$OUT"/post/*"$k"* | head -1)"
    "$BIN/llvm-dis" "$f" -o - 2>/dev/null > "$OUT/$k.x.ll" || cp "$f" "$OUT/$k.x.ll"
    sed -i '/^target triple/d; /^target datalayout/d' "$OUT/$k.x.ll"
    "$BIN/clang" -O2 -w -c -x ir "$OUT/$k.x.ll" -o "$OUT/$k.o"
done
cc -std=gnu11 -O2 -g -Wall -Wno-unused-function -I"$HERE/../include" -I"$HERE/../renderer/metal" -I"$HERE/../renderer/test" "$HERE/test_rays.c" "$OUT"/*.o -o "$OUT/test_rays" -lm -lpthread
"$OUT/test_rays" "${1:-1}" "${2:-12}"
