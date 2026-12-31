#!/bin/bash
# SPDX-License-Identifier: MIT
# Host test of registers that an instruction keeps for the next one (reuse.ll), after aco/build.sh. Only Blackwell's code has
# the flags for that, and always together with the one that keeps the warp's turn. No GPU needed.
# Usage: LLVM_CONFIG=llvm-config-21 aco/test/reuse.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="${WINDFALL_ACO_BUILD:-$HERE/../../build/windfall-aco}"
BIN="$("${LLVM_CONFIG:-llvm-config}" --bindir)"
grep -q /libnak.a "$ROOT/mesa.libs" || { echo "Skipped: built without Nvidia's compiler"; exit 0; }
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
"$BIN/llvm-as" "$HERE/reuse.ll" -o "$OUT/reuse.air"
FAILED=0
count() { # card, setting, what: how many instructions of the kernel have it
    env $2 "$ROOT/windfall-aco" --gfx "$1" --air "$OUT/reuse.air" --kernel matrix --local 64,1,1 --disasm -o "$OUT/k.paco" 2>&1 |
        tr -d '\0' | grep -Ec "$3" || true
}
check() { if test "$2" "$3" "$4"; then echo "$1: PASS"; else echo "$1: FAIL ($2 $3 $4)"; FAILED=1; fi; }
check "sm120 keeps shared factors" "$(count sm120 A=1 ' reuse=')" -ge 5
check "never without the warp's turn" "$(count sm120 A=1 ' reuse=[01]*$')" = 0
check "WINDFALL_NO_REUSE" "$(count sm120 WINDFALL_NO_REUSE=1 ' reuse=| keep')" = 0
check "sm86 has none" "$(count sm86 A=1 ' reuse=| keep')" = 0
exit "$FAILED"
