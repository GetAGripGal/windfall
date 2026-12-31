#!/bin/bash
# SPDX-License-Identifier: MIT
# Host test of structs with an array that is indexed at run time (structs.ll), after aco/build.sh: only the array stays in
# thread memory, and code that no value can reach goes. No GPU needed.
# Usage: LLVM_CONFIG=llvm-config-21 aco/test/structs.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="${WINDFALL_ACO_BUILD:-$HERE/../../build/windfall-aco}"
BIN="$("${LLVM_CONFIG:-llvm-config}" --bindir)"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
FAILED=0

"$BIN/llvm-as" "$HERE/structs.ll" -o "$OUT/structs.air"
check() { # kernel, bytes of thread memory, a constant that its code must have
    local got
    "$ROOT/windfall-aco" --gfx 12 --air "$OUT/structs.air" --kernel "$1" --local 64,1,1 --nir -o "$OUT/k.paco" > "$OUT/code" 2>&1 || true
    got="$(sed -n 's/^scratch: \([0-9]*\)$/\1/p' "$OUT/code" | tail -n 1)"
    if [ "${got:-0}" != "$2" ] || ! grep -aqF "$3" "$OUT/code"; then
        echo "$1: FAIL, ${got:-0} bytes of thread memory instead of $2, or no $3"
        tail -n 5 "$OUT/code"
        FAILED=1
    else
        echo "$1: PASS"
    fi
}
check split 808 "@load_scratch"
check whole 328 "@load_scratch"
check short 0 "0x00000009"
check constant 0 "0x00000009"
check pick 808 "@load_scratch"
exit "$FAILED"
