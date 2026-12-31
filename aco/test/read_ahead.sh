#!/bin/bash
# SPDX-License-Identifier: MIT
# Host test of a loop that reads buffers into threadgroup memory, waits and computes, after aco/build.sh: on Blackwell it
# reads the next round's values while it computes (paco_nak.c, read_ahead_loop), so the reads are there twice: ahead of the
# loop and in it. Not where the loop can end early, or orders buffers. Long arithmetic on the counter is done a round early
# too, behind the barrier (early_loop). Nvidia only. No GPU needed.
# Usage: LLVM_CONFIG=llvm-config-21 aco/test/read_ahead.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="${WINDFALL_ACO_BUILD:-$HERE/../../build/windfall-aco}"
BIN="$("${LLVM_CONFIG:-llvm-config}" --bindir)"
grep -q /libnak.a "$ROOT/mesa.libs" || { echo "Skipped: built without Nvidia's compiler"; exit 0; }
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
FAILED=0
{
    grep '^target' "$HERE/atomics.ll"
    python3 -I - <<'PY'
V, D, T = "<4 x float>", "ptr addrspace(1)", "ptr addrspace(3)"
print("@m = internal addrspace(3) global [64 x <4 x float>] undef, align 16\ndeclare void @air.wg.barrier(i32, i32)")
print(f"declare {V} @llvm.fma.v4f32({V}, {V}, {V})")
names = "sums", "ends_early", "orders_buffers", "divides"
for name in names:
    print(f"define void @{name}({D} %a, {D} %c, {D} %o, i32 %i, i32 %l) {{\nentry:\n  %n = load i32, {D} %c, align 4")
    print(f"  %w = zext i32 %l to i64\n  %j = xor i32 %l, 1\n  %jj = zext i32 %j to i64\n  %z = zext i32 %i to i64\n  br label %round\nround:")
    print(f"  %k = phi i32 [ 0, %entry ], [ %k1, %next ]\n  %s = phi {V} [ zeroinitializer, %entry ], [ %s1, %next ]")
    print("  %x0 = " + ("xor i32 %k, 19088743" if name == "divides" else "add i32 %k, 0"))
    for x in range(14 if name == "divides" else 0):  # arithmetic that takes a while, as a division does
        print(f"  %x{x + 1} = {('mul', 'lshr', 'xor')[x % 3]} i32 %x{x}, {(77773, 3, '%k')[x % 3]}")
    print(f"  %in = {'and i32 %x14, 255' if name == 'divides' else 'add i32 %x0, 0'}\n  %at = shl i32 %in, 6\n  %e = zext i32 %at to i64\n  %y = add i64 %e, %w\n  %p = getelementptr inbounds {V}, {D} %a, i64 %y")
    if name == "divides":  # some rounds read nothing, so the barrier is in a block of its own
        print(f"  %some = icmp ult i32 %in, 200\n  br i1 %some, label %read, label %join\nread:\n  %v0 = load {V}, {D} %p, align 16\n  br label %join")
        print(f"join:\n  %v = phi {V} [ zeroinitializer, %round ], [ %v0, %read ]")
    else:
        print(f"  %v = load {V}, {D} %p, align 16")
    print(f"  %q = getelementptr inbounds [64 x {V}], {T} @m, i64 0, i64 %w\n  store {V} %v, {T} %q, align 16")
    print(f"  call void @air.wg.barrier(i32 {3 if name == 'orders_buffers' else 2}, i32 1)")
    print(f"  %r = getelementptr inbounds [64 x {V}], {T} @m, i64 0, i64 %jj\n  %u = load {V}, {T} %r, align 16")
    print(f"  %s1 = call {V} @llvm.fma.v4f32({V} %u, {V} %v, {V} %s)\n  call void @air.wg.barrier(i32 2, i32 1)")
    if name == "ends_early":
        print(f"  %f = extractelement {V} %s1, i64 0\n  %big = fcmp ogt float %f, 1.0e3\n  br i1 %big, label %done, label %next")
    else:
        print("  br label %next")
    print("next:\n  %k1 = add nuw i32 %k, 1\n  %last = icmp eq i32 %k1, %n\n  br i1 %last, label %done, label %round\ndone:")
    print(f"  %po = getelementptr inbounds {V}, {D} %o, i64 %z\n  store {V} %s1, {D} %po, align 16\n  ret void\n}}")
print("!air.kernel = !{" + ", ".join(f"!{1 + i}" for i in range(len(names))) + "}\n!0 = !{}\n!9 = !{!10, !11, !12, !13, !14}")
for i, name in enumerate(names):
    print(f"!{1 + i} = !{{ptr @{name}, !0, !9}}")
for i, name in enumerate("acoil"):
    kind = ('!"air.%s", !"air.arg_type_name", !"uint"' % ("thread_position_in_grid" if name == "i" else "thread_position_in_threadgroup")
            if i > 2 else f'!"air.buffer", !"air.location_index", i32 {i}, i32 1, !"air.read_write", !"air.address_space", i32 1, '
            '!"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4"')
    print(f'!{10 + i} = !{{i32 {i}, {kind}, !"air.arg_name", !"{name}"}}')
PY
} > "$OUT/loop.ll"
"$BIN/llvm-as" "$OUT/loop.ll" -o "$OUT/loop.air"
while read -r gfx kernel want; do
    "$ROOT/windfall-aco" --gfx "$gfx" --air "$OUT/loop.air" --kernel "$kernel" --local 64,1,1 --disasm -o "$OUT/k.paco" > "$OUT/code" 2>&1 || true
    num=$(tr -d '\0' < "$OUT/code" | grep -Ec '= ld\.global.*b128' || true)
    if [ "$num" = "$want" ]; then
        echo "$kernel ($gfx): PASS"
    else
        echo "$kernel ($gfx): FAIL, $num reads and not $want"
        tail -n 5 "$OUT/code"
        FAILED=1
    fi
done <<'CASES'
sm120 sums 2
sm120 ends_early 1
sm120 orders_buffers 1
sm86 sums 1
CASES
# The next round's arithmetic is behind the barrier: early_loop
"$ROOT/windfall-aco" --gfx sm120 --air "$OUT/loop.air" --kernel divides --local 64,1,1 --disasm -o "$OUT/k.paco" > "$OUT/code" 2>&1 || true
if tr -d '\0' < "$OUT/code" | awk '/^block/ { b = 0 } / bar\.sync/ { b = 1 } b && /0x1234567/ { n = 1 } END { exit !n }'; then
    echo "arithmetic for the next round (sm120): PASS"
else
    echo "arithmetic for the next round (sm120): FAIL, it isn't behind the barrier"
    FAILED=1
fi
exit "$FAILED"
