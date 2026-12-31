#!/bin/bash
# SPDX-License-Identifier: MIT
# Host test of two choices for RDNA4, after aco/build.sh: small kernels get waves of 64 and others of 32, and a private array of 64
# words stays in registers if the kernel names most elements itself, but not if it calculates every index. No GPU needed.
# Usage: LLVM_CONFIG=llvm-config-21 aco/test/waves.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="${WINDFALL_ACO_BUILD:-$HERE/../../build/windfall-aco}"
BIN="$("${LLVM_CONFIG:-llvm-config}" --bindir)"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
unset WINDFALL_WAVE

python3 -I - "$HERE/scratch.ll" "$OUT/waves.ll" <<'PY'
import sys

source = open(sys.argv[1]).read()
start = source.index("define ")
head, tail = source[:start], source[source.index("\n}\n", start) + 3:].replace("ptr @array", "ptr @KERNEL")
def kernel(name, body):
    return "\n".join([f"define void @{name}(ptr addrspace(1) %b, i32 %i) {{", *body, "  ret void", "}", ""])
def at(p, array, index):
    return f"  {p} = getelementptr inbounds [64 x i32], ptr {array}, i64 0, i64 {index}"
# small: b[i] = b[i] * 3
small = ["  %n = zext i32 %i to i64", "  %p = getelementptr inbounds i32, ptr addrspace(1) %b, i64 %n",
         "  %v = load i32, ptr addrspace(1) %p, align 4", "  %w = mul i32 %v, 3", "  store i32 %w, ptr addrspace(1) %p, align 4"]
# named: 64 words, a[k] = b[i + k]; 100 times: a[k] = a[k] * 5 + a[k + 1] for each k by name; b[i] = a[i % 64]
named = ["  %a = alloca [64 x i32], align 4"]
for k in range(64):
    named += [f"  %i{k} = add i32 %i, {k}", f"  %z{k} = zext i32 %i{k} to i64",
              f"  %q{k} = getelementptr inbounds i32, ptr addrspace(1) %b, i64 %z{k}",
              f"  %v{k} = load i32, ptr addrspace(1) %q{k}, align 4", at(f"%f{k}", "%a", k), f"  store i32 %v{k}, ptr %f{k}, align 4"]
named += ["  br label %walk", "walk:", "  %r = phi i32 [ 0, %0 ], [ %r1, %walk ]"]
for k in range(64):
    named += [f"  %x{k} = load i32, ptr %f{k}, align 4", f"  %y{k} = load i32, ptr %f{(k + 1) % 64}, align 4",
              f"  %m{k} = mul i32 %x{k}, 5", f"  %s{k} = add i32 %m{k}, %y{k}", f"  store i32 %s{k}, ptr %f{k}, align 4"]
end = ["  %last = urem i32 %i, 64", "  %lz = zext i32 %last to i64", at("%lp", "%a", "%lz"), "  %lv = load i32, ptr %lp, align 4",
       "  store i32 %lv, ptr addrspace(1) %q0, align 4"]
named += ["  %r1 = add i32 %r, 1", "  %rd = icmp eq i32 %r1, 100", "  br i1 %rd, label %end, label %walk", "end:", *end]
# guarded: the same, but the loop may run zero times, and the places are calculated in a block that is skipped then
fill = named[:named.index("walk:") - 1]
loop = [line.replace("ptr %f", "ptr %g").replace("%0 ]", "%pre ]") for line in named[named.index("walk:"):named.index("end:")]]
guarded = fill + ["  %go = icmp sgt i32 %i, 0", "  br i1 %go, label %pre, label %end", "pre:"]
guarded += [at(f"%g{k}", "%a", k) for k in range(64)] + ["  br label %walk"] + loop + ["end:", *end]
# calculated: the same array, with a run-time index in the loop
calculated = named[:named.index("walk:") + 2]
calculated += ["  %c = add i32 %r, %i", "  %cm = urem i32 %c, 64", "  %cz = zext i32 %cm to i64", at("%cp", "%a", "%cz"),
               "  %d = mul i32 %c, 7", "  %dm = urem i32 %d, 64", "  %dz = zext i32 %dm to i64", at("%dp", "%a", "%dz")]
for k in range(16):
    calculated += [f"  %x{k} = load i32, ptr %{'cd'[k % 2]}p, align 4", f"  %s{k} = add i32 %x{k}, {k * 3 + 1}",
                   f"  store i32 %s{k}, ptr %{'dc'[k % 2]}p, align 4"]
calculated += ["  %r1 = add i32 %r, 1", "  %rd = icmp eq i32 %r1, 100", "  br i1 %rd, label %end, label %walk", "end:", *end]
for name, body in ("small", small), ("named", named), ("guarded", guarded), ("calculated", calculated):
    open(sys.argv[2].replace("waves", name), "w").write(head + kernel(name, body) + tail.replace("KERNEL", name))
PY
FAILED=0
expect() { # kernel, threadgroup, lanes per wave, 1 if it uses scratch memory
    "$BIN/llvm-as" "$OUT/$1.ll" -o "$OUT/$1.air"
    "$ROOT/windfall-aco" --gfx 12 --air "$OUT/$1.air" --kernel "$1" --local "$2" -o "$OUT/k.paco" > "$OUT/log" 2>&1 || true
    if python3 -I - "$OUT/k.paco" "$3" "$4" <<'PY'
import struct, sys
h = struct.unpack_from("<19I", open(sys.argv[1], "rb").read())  # paco_header in amdgpu/paco.h
sys.exit((32 if h[8] >> 31 else 64) != int(sys.argv[2]) or (h[11] > 0) != (sys.argv[3] == "1"))
PY
    then echo "$1 ($2): PASS"
    else echo "$1 ($2): FAIL, it should have waves of $3"; tail -n 3 "$OUT/log"; FAILED=1; fi
    rm -f "$OUT/k.paco"
}
expect small 64,1,1 64 0
expect small 32,1,1 32 0
expect named 64,1,1 32 0
expect guarded 64,1,1 32 0
expect calculated 64,1,1 32 1
exit "$FAILED"
