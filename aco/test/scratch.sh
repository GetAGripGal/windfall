#!/bin/bash
# SPDX-License-Identifier: MIT
# Host test of a kernel with a private array too large for registers (scratch.ll), after aco/build.sh: every family keeps
# it in scratch memory, and GFX8 and 10 are given its address. No GPU needed.
# Usage: LLVM_CONFIG=llvm-config-21 aco/test/scratch.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="${WINDFALL_ACO_BUILD:-$HERE/../../build/windfall-aco}"
BIN="$("${LLVM_CONFIG:-llvm-config}" --bindir)"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
FAILED=0

"$BIN/llvm-as" "$HERE/scratch.ll" -o "$OUT/scratch.air"
for gfx in 8 10 10.1 11 12; do
    "$ROOT/windfall-aco" --gfx "$gfx" --air "$OUT/scratch.air" --kernel array --local 64,1,1 --disasm -o "$OUT/k.paco" > "$OUT/code" 2>&1 || true
    # the address is in s10 and s11, and the wave's offset behind the threadgroup's three numbers, in s15
    case "$gfx" in
        8) want='buffer_load_dword .*s\[15\] offen swizzled storage:scratch' ;;
        10|10.1) want='s_add_u32 .*s\[10\], .*s\[15\]' ;;
        *) want='scratch_load_dword' ;;
    esac
    if ! grep -aqE "$want" "$OUT/code"; then
        echo "array (GFX$gfx): FAIL, its code has no $want"
        tail -n 5 "$OUT/code"
        FAILED=1
    elif python3 -I - "$OUT/k.paco" "$gfx" <<'PY'
import struct, sys
h = struct.unpack_from("<19I", open(sys.argv[1], "rb").read())
rsrc2, user, scratch = h[3], h[8], h[11]  # paco_header in amdgpu/paco.h
unit = 256 if float(sys.argv[2]) >= 11 else 1024
lanes = 32 if user >> 31 else 64  # PACO_WAVE32
user &= 0x7fffffff
right = (rsrc2 & 1 and rsrc2 >> 1 & 31 == user == (10 if unit == 256 else 12)
         and scratch == (1100 * 4 * lanes + unit - 1) // unit * unit)
sys.exit(not right)
PY
    then
        echo "array (GFX$gfx): PASS"
    else
        echo "array (GFX$gfx): FAIL, its header is wrong"
        FAILED=1
    fi
done
# GFX8 with WINDFALL_WIDE_SCRATCH=1: the 20 words of a record are written four at a time
"$BIN/llvm-as" "$HERE/records.ll" -o "$OUT/records.air"
WINDFALL_PASSES=1 WINDFALL_WIDE_SCRATCH=1 "$ROOT/windfall-aco" --gfx 8 --air "$OUT/records.air" --kernel records --local 64,1,1 --disasm \
    -o "$OUT/k.paco" > "$OUT/code" 2>&1 || true
if [ "$(grep -ac 'buffer_store_dwordx4 .*storage:scratch' "$OUT/code")" = 5 ] && ! grep -aq 'buffer_store_dword .*storage:scratch' "$OUT/code"; then
    echo "records (GFX8): PASS"
else
    echo "records (GFX8): FAIL, not five stores of four words"
    FAILED=1
fi
# and what is spilled behind an array of 5,120 bytes starts at whole pieces: 1,024 bytes of the wave's memory
"$BIN/llvm-as" "$HERE/spills.ll" -o "$OUT/spills.air"
WINDFALL_PASSES=1 WINDFALL_WIDE_SCRATCH=1 "$ROOT/windfall-aco" --gfx 8 --air "$OUT/spills.air" --kernel spills --local 64,1,1 --disasm \
    -o "$OUT/k.paco" > "$OUT/code" 2>&1 || true
if python3 -I - "$OUT/code" <<'PY'
import re, sys
at, seen, bad = {}, 0, 0
for line in open(sys.argv[1], errors="replace"):
    if m := re.search(r"%(\d+):s\[\d+\] = (?:s_mov_b32|p_parallelcopy) (0x[0-9a-f]+)$", line.strip()):
        at[m[1]] = int(m[2], 16)
    if "storage:vgpr_spill" in line:
        seen += 1
        bad += any(at.get(n, 0) % 1024 for n in re.findall(r"%(\d+):s\[\d+\]", line) if n != "0")
sys.exit(seen < 100 or bad > 0 or not any(v >= 0x50000 for v in at.values()))
PY
then
    echo "spills (GFX8): PASS"
else
    echo "spills (GFX8): FAIL"
    FAILED=1
fi
exit "$FAILED"
