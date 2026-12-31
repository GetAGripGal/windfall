#!/bin/bash
# SPDX-License-Identifier: MIT
# Host test of mesa/patches/aco-code-prefetch.patch, after aco/build.sh: a kernel with 200 KB of code for RDNA4 asks for each of
# its lines ahead of running it. A small one, and RDNA3's, ask for none. No GPU needed.
# Usage: LLVM_CONFIG=llvm-config-21 aco/test/prefetch.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="${WINDFALL_ACO_BUILD:-$HERE/../../build/windfall-aco}"
BIN="$("${LLVM_CONFIG:-llvm-config}" --bindir)"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT

python3 -I - "$HERE/scratch.ll" "$OUT" <<'PY'
import re
import sys

source = open(sys.argv[1]).read()
name = re.search(r"!\{ptr @(\w+),", source[source.index("!air.kernel"):]).group(1)
start = source.index("define ")
head, tail = source[:start], source[source.index("\n}\n", start) + 3:]
signature = source[start:source.index("{", start) + 1]
buffer = re.search(r"ptr addrspace\(1\)[^%]*(%\w+)", signature).group(1)
for size, count in ("small", 10), ("large", 1200):  # if (v > 7k) { 24 values; store one, keep one }
    code = [signature, f"  %v0 = load i32, ptr addrspace(1) {buffer}, align 4", "  br label %h1"]
    for k in range(1, count + 1):
        a, b = f"%v{k - 1}", f"%v{max(0, k - 7)}"
        code += [f"h{k}:", f"  %c{k} = icmp ugt i32 {a}, {k * 7}", f"  br i1 %c{k}, label %t{k}, label %j{k}", f"t{k}:",
                 f"  %x{k}_0 = mul i32 {a}, {b}"]
        code += [f"  %x{k}_{m} = {'add' if m % 2 else 'xor'} i32 %x{k}_{m - 1}, {(b, a)[m % 2]}" for m in range(1, 24)]
        code += [f"  %q{k} = getelementptr inbounds i32, ptr addrspace(1) {buffer}, i64 {k}",
                 f"  store i32 %x{k}_20, ptr addrspace(1) %q{k}, align 4", f"  br label %j{k}", f"j{k}:",
                 f"  %v{k} = phi i32 [ {a}, %h{k} ], [ %x{k}_23, %t{k} ]", f"  br label %{f'h{k + 1}' if k < count else 'end'}"]
    code += ["end:", f"  store i32 %v{count}, ptr addrspace(1) {buffer}, align 4", "  ret void", "}", ""]
    open(f"{sys.argv[2]}/{size}.ll", "w").write(head + "\n".join(code) + tail)
open(f"{sys.argv[2]}/name", "w").write(name)
PY
FAILED=0
for run in "small 12" "large 11" "large 12"; do
    read -r size gfx <<<"$run"
    "$BIN/llvm-as" "$OUT/$size.ll" -o "$OUT/$size.air"
    "$ROOT/windfall-aco" --gfx "$gfx" --air "$OUT/$size.air" --kernel "$(cat "$OUT/name")" --local 64,1,1 -o "$OUT/k.paco" >"$OUT/log" 2>&1 ||
        { tail -5 "$OUT/log"; exit 1; }
    python3 -I - "$OUT/k.paco" "$size (GFX$gfx)" "$([ "$run" = "large 12" ] && echo 1 || echo 0)" <<'PY' || FAILED=1
import struct
import sys

data = open(sys.argv[1], "rb").read()
words = struct.unpack(f"<{len(data) // 4}I", data[:len(data) // 4 * 4])
asked, count, start = set(), 0, None
for i in range(len(words) - 1):
    if words[i] == 0xb9800601 and words[i + 1] == 1 and start is None:  # s_setreg_imm32_b32 hwreg(MODE, 24, 1), 1
        start = i
    if start is not None and words[i] & 0xfffff03f == 0xf404a000 and words[i + 1] >> 24 == 0xf8:  # s_prefetch_inst_pc_rel
        count += 1
        first = ((i - start) * 4 + (words[i + 1] & 0xffffff)) // 64
        asked.update(range(first, first + (words[i] >> 6 & 31) + 1))
if sys.argv[3] == "0":
    good = not count and start is None
else:
    lines = (len(words) - start) * 4 // 64
    missing = [n for n in range(lines - 2) if n not in asked]
    good = count and lines > 1500 and len(missing) < lines // 100
    print(f"{lines} lines of code, {len(missing)} of them not asked for")
print(f"{sys.argv[2]}: {count} prefetches: {'PASS' if good else 'FAIL'}")
sys.exit(not good)
PY
done
exit "$FAILED"
