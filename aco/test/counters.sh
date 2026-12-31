#!/bin/bash
# SPDX-License-Identifier: MIT
# Host test of threads that add to one counter (counters.ll), after aco/build.sh: on Nvidia, a warp adds once for all of its
# threads. No GPU needed.
# Usage: LLVM_CONFIG=llvm-config-21 aco/test/counters.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="${WINDFALL_ACO_BUILD:-$HERE/../../build/windfall-aco}"
BIN="$("${LLVM_CONFIG:-llvm-config}" --bindir)"
grep -q /libnak.a "$ROOT/mesa.libs" || { echo "Skipped: built without Nvidia's compiler"; exit 0; }
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
"$BIN/llvm-as" "$HERE/counters.ll" -o "$OUT/counters.air"
FAILED=0
for gfx in sm86 sm120; do
    code="$("$ROOT/windfall-aco" --gfx "$gfx" --air "$OUT/counters.air" --kernel count --local 64,1,1 --disasm -o "$OUT/k.paco" 2>&1 | tr -d '\0')" || true
    # the number of threads that count, the add by one of them, and its result for the others
    if grep -q 'popc' <<< "$code" && [ "$(grep -c 'atom.add' <<< "$code")" = 1 ] && grep -q 'shfl' <<< "$code"; then
        echo "count ($gfx): PASS"
    else
        echo "count ($gfx): FAIL"; echo "$code"; FAILED=1
    fi
    # threads that add different amounts: still one add for the warp
    code="$("$ROOT/windfall-aco" --gfx "$gfx" --air "$OUT/counters.air" --kernel amounts --local 64,1,1 --disasm -o "$OUT/k.paco" 2>&1 | tr -d '\0')" || true
    if [ "$(grep -c 'atom.add' <<< "$code")" = 1 ] && grep -q 'shfl' <<< "$code"; then
        echo "amounts ($gfx): PASS"
    else
        echo "amounts ($gfx): FAIL"; echo "$code"; FAILED=1
    fi
done
exit "$FAILED"
