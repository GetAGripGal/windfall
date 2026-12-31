#!/bin/bash
# SPDX-License-Identifier: MIT
# Host test of a loop over a matrix product, after aco/build.sh: on Blackwell a round has all of its loads before its first
# product (paco_nak.c, load_first), and not where the round also stores. Nvidia only. No GPU needed.
# Usage: LLVM_CONFIG=llvm-config-21 aco/test/load_first.sh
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
V, P = "<4 x float>", "ptr addrspace(1)"
print(f"declare {V} @llvm.fma.v4f32({V}, {V}, {V})")
for name in "product", "stores":  # each round: 4 rows of 4 vectors times 4 columns of 4 numbers
    print(f"define void @{name}({P} %a, {P} %b, {P} %o, i32 %i, {P} %c) {{\nentry:\n  %n = load i32, {P} %c, align 4")
    print(f"  %w = zext i32 %i to i64\n  %po = getelementptr inbounds {V}, {P} %o, i64 %w\n  br label %round\nround:")
    print("  %k = phi i32 [ 0, %entry ], [ %k1, %round ]")
    for r in range(16):
        print(f"  %s{r} = phi {V} [ zeroinitializer, %entry ], [ %t{r}_3, %round ]")
    print("  %k1 = add nuw nsw i32 %k, 1\n  %kk = shl i32 %k, 4\n  %z = zext i32 %kk to i64\n  %y = add i64 %z, %w")
    for x in "ab":
        print(f"  %p{x} = getelementptr inbounds {V}, {P} %{x}, i64 %y")
    for c in range(4):
        print(f"  %pb{c} = getelementptr inbounds {V}, {P} %pb, i64 {c}\n  %b{c} = load {V}, {P} %pb{c}, align 16")
    for j in range(4):
        for r in range(4):
            print(f"  %pa{j}_{r} = getelementptr inbounds {V}, {P} %pa, i64 {4 * j + r}\n  %a{j}_{r} = load {V}, {P} %pa{j}_{r}, align 16")
        for c in range(4):
            print(f"  %f{j}_{c} = shufflevector {V} %b{c}, {V} undef, <4 x i32> <" + ", ".join([f"i32 {j}"] * 4) + ">")
            for r in range(4):
                old = f"%t{4 * c + r}_{j - 1}" if j else f"%s{4 * c + r}"
                print(f"  %t{4 * c + r}_{j} = call {V} @llvm.fma.v4f32({V} %a{j}_{r}, {V} %f{j}_{c}, {V} {old})")
    if name == "stores":
        print(f"  store {V} %t0_3, {P} %po, align 16")
    print("  %more = icmp ult i32 %k1, %n\n  br i1 %more, label %round, label %done\ndone:")
    for r in range(16):
        print(f"  %q{r} = getelementptr inbounds {V}, {P} %po, i64 {r}\n  store {V} %t{r}_3, {P} %q{r}, align 16")
    print("  ret void\n}")
print("!air.kernel = !{!1, !2}\n!0 = !{}\n!1 = !{ptr @product, !0, !3}\n!2 = !{ptr @stores, !0, !3}\n!3 = !{!4, !5, !6, !7, !8}")
for i, (at, name) in enumerate([(0, "a"), (1, "b"), (2, "o"), (None, "i"), (4, "c")]):
    kind = ('!"air.thread_position_in_grid", !"air.arg_type_name", !"uint"' if at is None else
            f'!"air.buffer", !"air.location_index", i32 {at}, i32 1, !"air.read_write", !"air.address_space", i32 1, '
            '!"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4"')
    print(f'!{4 + i} = !{{i32 {i}, {kind}, !"air.arg_name", !"{name}"}}')
PY
} > "$OUT/product.ll"
"$BIN/llvm-as" "$OUT/product.ll" -o "$OUT/product.air"
late() { # card, kernel: loads that follow a product in the block with the most products
    "$ROOT/windfall-aco" --gfx "$1" --air "$OUT/product.air" --kernel "$2" --local 64,1,1 --disasm -o "$OUT/k.paco" 2>&1 | tr -d '\0' |
        awk '/^block/ { if (f > most) { most = f; n = l }; f = l = 0 }
             / ffma/ { f++ } / ld\.global/ && f { l++ }
             END { if (f > most) { most = f; n = l }; print most ? n : "no products" }'
}
check() { if test "$2" "$3" "$4"; then echo "$1: PASS"; else echo "$1: FAIL ($2 $3 $4)"; FAILED=1; fi; }
check "a round's loads come first" "$(late sm120 product)" = 0
check "not in a round that stores" "$(late sm120 stores)" != 0
check "not on sm86" "$(late sm86 product)" != 0
exit "$FAILED"
