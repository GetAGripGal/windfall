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
# @constant again, but its loop goes through a switch: 70 cases that go on, and 70 with a block each, which use x.c if x.n isn't 0
{
    sed '/^define void @constant/,$d' "$HERE/structs.ll"
    echo 'define void @cases(ptr addrspace(1) %b, i32 %i) {'
    sed '1,/^define void @constant/d;/^loop:/,$d' "$HERE/structs.ll"
    echo 'loop:
  %r = phi i32 [ 0, %0 ], [ %r1, %next ]
  %q = add i32 %i, %r
  switch i32 %q, label %next ['
    for ((k = 0; k < 70; k++)); do echo "    i32 $k, label %next   i32 $((k + 100)), label %c$k"; done
    echo '  ]'
    for ((k = 0; k < 70; k++)); do
        echo "c$k:
  %n$k = load i32, ptr %np, align 4
  %none$k = icmp eq i32 %n$k, 0
  br i1 %none$k, label %next, label %some$k
some$k:
  %m$k = add i32 %n$k, 1
  store i32 %m$k, ptr %np, align 4
  %e$k = getelementptr inbounds %s, ptr %x, i64 0, i32 2, i32 %n$k
  store i32 $k, ptr %e$k, align 4
  store i32 %q, ptr %x, align 16
  br label %next"
    done
    sed '1,/^define void @constant/d;/^}/q' "$HERE/structs.ll" | sed -n '/^next:/,$p'
    echo '!air.kernel = !{!1}'
    sed -n '/^!0 =/p;/^!1 =/s/@split/@cases/p;/^![234] =/p' "$HERE/structs.ll"
} > "$OUT/cases.ll"
# a big %s: its head, which the loop writes, stays with the array, and its tail is a constant
sed 's/\[40 x %c\]/[100 x %c]/;s/i64 812/i64 2012/' "$HERE/structs.ll" > "$OUT/big.ll"
"$BIN/llvm-as" "$OUT/big.ll" -o "$OUT/big.air"
"$BIN/llvm-as" "$OUT/cases.ll" -o "$OUT/cases.air"
check() { # kernel, bytes of thread memory, what its code must have, file
    local got
    "$ROOT/windfall-aco" --gfx 12 --air "$OUT/${4:-structs}.air" --kernel "$1" --local 64,1,1 --nir -o "$OUT/k.paco" > "$OUT/code" 2>&1 || true
    got="$(sed -n 's/^scratch: \([0-9]*\)$/\1/p' "$OUT/code" | tail -n 1)"
    if [ "${got:-0}" != "$2" ] || ! grep -aqE "$3" "$OUT/code"; then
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
check cases 0 "0x00000009" cases
size="$(sed -n 's/.*: \([0-9]*\) dwords of .*/\1/p' "$OUT/code")"
if [ "${size:-999}" -gt 100 ]; then
    echo "cases: FAIL, code that nothing reaches is still there ($size dwords)"
    FAILED=1
fi
check split 2012 "imul .*\(0x5\)" big
check pick 808 "@load_scratch"
exit "$FAILED"
