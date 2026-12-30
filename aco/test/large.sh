#!/bin/bash
# SPDX-License-Identifier: MIT
# Host test of a kernel with 9,000 blocks for Nvidia cards, after aco/build.sh: compiling it takes less than 350 MiB of memory.
# With sets of live values that grow with blocks times values it took 616 (mesa/patches/nak-live-sets.patch). No GPU needed.
# Usage: LLVM_CONFIG=llvm-config-21 aco/test/large.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="${WINDFALL_ACO_BUILD:-$HERE/../../build/windfall-aco}"
BIN="$("${LLVM_CONFIG:-llvm-config}" --bindir)"
grep -q /libnak.a "$ROOT/mesa.libs" || { echo "skipped: this build has no compiler for Nvidia cards"; exit 0; }
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT

python3 - "$HERE/addresses.ll" "$OUT/large.ll" <<'PY'
import sys

COUNT = 3000
source = open(sys.argv[1]).read()
at = source.index("!air.kernel")
code = ["define void @large(ptr addrspace(2) %args, ptr addrspace(1) %o, i32 %i) {",
        "  %n = zext i32 %i to i64",
        "  %b0 = getelementptr inbounds i32, ptr addrspace(1) %o, i64 %n",
        "  %v0 = load i32, ptr addrspace(1) %b0, align 4",
        "  br label %h1"]
for k in range(1, COUNT + 1):  # if (v > 7k) { 24 values; store one, keep one }
    a, b = f"%v{k - 1}", f"%v{max(0, k - 7)}"
    code += [f"h{k}:", f"  %c{k} = icmp ugt i32 {a}, {k * 7}", f"  br i1 %c{k}, label %t{k}, label %j{k}", f"t{k}:",
             f"  %x{k}_0 = mul i32 {a}, {b}"]
    code += [f"  %x{k}_{m} = {'add' if m % 2 else 'xor'} i32 %x{k}_{m - 1}, {('%i', b, a)[m % 3]}" for m in range(1, 24)]
    code += [f"  %q{k} = getelementptr inbounds i32, ptr addrspace(1) %b0, i64 {k}",
             f"  store i32 %x{k}_20, ptr addrspace(1) %q{k}, align 4", f"  br label %j{k}", f"j{k}:",
             f"  %v{k} = phi i32 [ {a}, %h{k} ], [ %x{k}_23, %t{k} ]", f"  br label %{f'h{k + 1}' if k < COUNT else 'end'}"]
code += ["end:", f"  store i32 %v{COUNT}, ptr addrspace(1) %b0, align 4", "  ret void", "}"]
listed = source[at:].replace("!16, !17}", "!16, !17, !18}", 1)
assert listed != source[at:]
open(sys.argv[2], "w").write(source[:at] + "\n".join(code) + "\n" + listed + "\n!18 = !{ptr @large, !10, !11}\n")
PY
"$BIN/llvm-as" "$OUT/large.ll" -o "$OUT/large.air"
python3 - "$ROOT/windfall-aco" "$OUT/large.air" "$OUT/large.paco" <<'PY'
import resource
import subprocess
import sys

failed = False
for gfx in "sm86", "sm120":
    run = subprocess.run([sys.argv[1], "--gfx", gfx, "--air", sys.argv[2], "--kernel", "large", "--local", "64,1,1", "-o", sys.argv[3]],
                         capture_output=True)
    peak = resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss // (1 << 20 if sys.platform == "darwin" else 1 << 10)
    good = run.returncode == 0 and peak < 350
    print(f"large ({gfx}): {'PASS' if good else 'FAIL'}, at most {peak} MiB")
    if run.returncode:
        print((run.stdout + run.stderr)[-500:])
    failed |= not good
sys.exit(failed)
PY
