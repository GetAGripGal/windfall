#!/bin/bash
# SPDX-License-Identifier: MIT
# Host test of which kernels may have the warps of a threadgroup on different processors (spread.ll), after aco/build.sh:
# not where they wait for each other, or where the last one has fewer than 32 threads. On Blackwell also which ones may go
# out half full: not where threads look at others of their SIMD-group. Nvidia only. No GPU needed.
# Usage: LLVM_CONFIG=llvm-config-21 aco/test/spread.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="${WINDFALL_ACO_BUILD:-$HERE/../../build/windfall-aco}"
BIN="$("${LLVM_CONFIG:-llvm-config}" --bindir)"
grep -q /libnak.a "$ROOT/mesa.libs" || { echo "Skipped: built without Nvidia's compiler"; exit 0; }
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
FAILED=0

"$BIN/llvm-as" "$HERE/spread.ll" -o "$OUT/spread.air"
for gfx in sm86 sm120; do
    while read -r kernel size want; do
        if [ "$gfx" = sm86 ]; then want=${want%+halves}; fi
        "$ROOT/windfall-aco" --gfx "$gfx" --air "$OUT/spread.air" --kernel "$kernel" --local "$size" -o "$OUT/k.paco" > "$OUT/log" 2>&1 ||
            { cat "$OUT/log"; FAILED=1; continue; }
        warps=$(python3 -I -c 'import struct, sys; n = struct.unpack_from("<9I", open(sys.argv[1], "rb").read())[8]; print(str(n & ~(1 << 30)) + "+halves" * (n >> 30 & 1))' "$OUT/k.paco") # user_sgprs
        if [ "$warps" = "$want" ]; then
            echo "$kernel $size ($gfx): PASS"
        else
            echo "$kernel $size ($gfx): FAIL, $warps warps to take apart, not $want"
            FAILED=1
        fi
    done <<'CASES'
apart 8,32,1 8+halves
lanes 8,32,1 8
apart 8,4,1 0
apart 40,1,1 0
waits 8,32,1 0
CASES
done
exit "$FAILED"
