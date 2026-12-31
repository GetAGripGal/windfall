#!/bin/bash
# SPDX-License-Identifier: MIT
# Host test of a loop with more values than registers, after aco/build.sh. Each round goes one of 16 ways, which uses 24 of
# 300 values and changes 12. The others should stay where they are in memory. Nvidia only. No GPU needed.
# Usage: LLVM_CONFIG=llvm-config-21 aco/test/loops.sh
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
import random
random.seed(1)
N, WAYS = 300, 16
print("define void @rounds(ptr addrspace(1) %b, i32 %i) {\nentry:\n  %w = mul i32 %i, 1024")
for k in range(N):
    print(f"  %a{k} = add i32 %w, {k}\n  %z{k} = zext i32 %a{k} to i64")
    print(f"  %p{k} = getelementptr inbounds i32, ptr addrspace(1) %b, i64 %z{k}")
    print(f"  %s{k} = load i32, ptr addrspace(1) %p{k}, align 4")
print("  br label %head\nhead:\n  %n = phi i32 [ 0, %entry ], [ %n1, %next ]")
for k in range(N):
    print(f"  %v{k} = phi i32 [ %s{k}, %entry ], [ %x{k}, %next ]")
print("  %nz = zext i32 %n to i64\n  %o = getelementptr inbounds i32, ptr addrspace(1) %b, i64 %nz")
print("  %way = load i32, ptr addrspace(1) %o, align 4\n  %n1 = add i32 %n, 1")
print("  switch i32 %way, label %done [" + " ".join(f"i32 {w}, label %w{w}" for w in range(WAYS)) + " ]")
new = {}
for w in range(WAYS):
    print(f"w{w}:")
    last = f"%v{w % 4}"
    for j in range(24):
        print(f"  %w{w}m{j} = {random.choice(['mul', 'xor', 'add'])} i32 {last}, %v{random.randrange(N)}")
        last = f"%w{w}m{j}"
    for j, k in enumerate(random.sample(range(N), 12)):
        print(f"  %w{w}d{j} = xor i32 %w{w}m{2 * j}, {j * 77 + 1}")
        new[w, k] = f"%w{w}d{j}"
    print("  br label %next")
print("next:")
for k in range(N):
    print(f"  %x{k} = phi i32 " + ", ".join(f"[ {new.get((w, k), f'%v{k}')}, %w{w} ]" for w in range(WAYS)))
print("  br label %head\ndone:")
for k in range(N):
    print(f"  store i32 %v{k}, ptr addrspace(1) %p{k}, align 4")
print("  ret void\n}")
PY
    cat <<'LL'
!air.kernel = !{!1}
!0 = !{}
!1 = !{ptr @rounds, !0, !2}
!2 = !{!3, !4}
!3 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"b"}
!4 = !{i32 1, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"i"}
LL
} > "$OUT/loops.ll"
"$BIN/llvm-as" "$OUT/loops.ll" -o "$OUT/loops.air"
for gfx in sm86 sm120; do
    "$ROOT/windfall-aco" --gfx "$gfx" --air "$OUT/loops.air" --kernel rounds --local 64,1,1 --disasm -o "$OUT/k.paco" > "$OUT/code" 2>&1 || true
    # The kernel is there three times, for different numbers of threads at once. All three together took 5230 when loops
    # started each round with as many values in registers as fit, and take 4400 now. Blackwell keeps more in registers: all
    # it has, not 32.
    num=$(tr -d '\0' < "$OUT/code" | grep -aEc '(ld|st)\.local' || true)
    least=3000 most=4800
    if [ "$gfx" = sm120 ]; then least=1000 most=1700; fi
    if [ "$num" -ge "$least" ] && [ "$num" -le "$most" ]; then
        echo "rounds ($gfx): PASS, $num accesses of thread memory"
    else
        echo "rounds ($gfx): FAIL, $num accesses of thread memory"
        FAILED=1
    fi
done
exit "$FAILED"
