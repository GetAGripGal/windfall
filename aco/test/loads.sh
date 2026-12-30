#!/bin/bash
# SPDX-License-Identifier: MIT
# Host test of how Nvidia shaders read global memory, after aco/build.sh with NAK: values of 8 and 16 bits next to each
# other come in whole words at any alignment, vectors element by element, plain loads may use the processor's cache, volatile ones may not, and
# a barrier empties that cache. Large constant tables are read from behind the code. A kernel can have more loads under way than there are scoreboards for. And small integers become floats without the unit for that. No GPU needed.
# Usage: LLVM_CONFIG=llvm-config-21 aco/test/loads.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="${WINDFALL_ACO_BUILD:-$HERE/../../build/windfall-aco}"
BIN="$("${LLVM_CONFIG:-llvm-config}" --bindir)"
grep -q /libnak.a "$ROOT/mesa.libs" || { echo "no Nvidia compiler in this build"; exit 0; }
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
FAILED=0

# row: the dot product of a row of llama.cpp's q8_0 blocks (half scale; char q[32]) with floats, 8 values a step
{
    grep '^target' "$HERE/atomics.ll"
    echo 'declare void @air.wg.barrier(i32, i32)'
    echo 'declare float @air.convert.f.f32.s.i8(i8)'
    echo 'declare float @air.convert.f.f32.f.f16(half)'
    echo '%block = type { half, [32 x i8] }'
    echo 'define void @row(ptr addrspace(1) %a, ptr addrspace(1) %o, i32 %i) {'
    echo 'entry:'
    echo '  br label %loop'
    echo 'loop:'
    echo '  %k = phi i32 [ 0, %entry ], [ %next, %loop ]'
    echo '  %sum = phi float [ 0.0, %entry ], [ %s8, %loop ]'
    echo '  %at = add i32 %k, %i'
    echo '  %n = zext i32 %at to i64'
    echo '  %ps = getelementptr inbounds %block, ptr addrspace(1) %a, i64 %n, i32 0'
    echo '  %h = load half, ptr addrspace(1) %ps, align 2'
    echo '  %scale = call float @air.convert.f.f32.f.f16(half %h)'
    echo '  %s0 = fadd float %sum, 0.0'
    for j in 0 1 2 3 4 5 6 7; do
        echo "  %p$j = getelementptr inbounds %block, ptr addrspace(1) %a, i64 %n, i32 1, i64 $j"
        echo "  %q$j = load i8, ptr addrspace(1) %p$j, align 1"
        echo "  %f$j = call float @air.convert.f.f32.s.i8(i8 %q$j)"
        echo "  %x$j = getelementptr inbounds float, ptr addrspace(1) %o, i64 $((j + 8))"
        echo "  %y$j = load float, ptr addrspace(1) %x$j, align 4"
        echo "  %m$j = fmul float %f$j, %y$j"
        echo "  %t$j = fmul float %m$j, %scale"
        echo "  %s$((j + 1)) = fadd float %s$j, %t$j"
    done
    echo '  %next = add i32 %k, 1'
    echo '  %more = icmp ult i32 %next, 100'
    echo '  br i1 %more, label %loop, label %done'
    echo 'done:'
    echo '  %r = getelementptr inbounds float, ptr addrspace(1) %o, i64 0'
    echo '  store float %s8, ptr addrspace(1) %r, align 4'
    echo '  ret void'
    echo '}'
    for kind in plain volatile threadgroup; do
        flags=1; access=; case $kind in volatile) access=volatile ;; threadgroup) flags=2 ;; esac # mem_device, mem_threadgroup
        echo "define void @$kind(ptr addrspace(1) %a, ptr addrspace(1) %o, i32 %i) {"
        echo '  %n = zext i32 %i to i64'
        echo '  %p = getelementptr inbounds i32, ptr addrspace(1) %a, i64 %n'
        echo "  %v = load $access i32, ptr addrspace(1) %p, align 4"
        echo "  call void @air.wg.barrier(i32 $flags, i32 1)"
        echo "  %w = load $access i32, ptr addrspace(1) %p, align 4"
        echo '  %s = add i32 %v, %w'
        echo '  %q = getelementptr inbounds i32, ptr addrspace(1) %o, i64 %n'
        echo '  store i32 %s, ptr addrspace(1) %q, align 4'
        echo '  ret void'
        echo '}'
    done
    # float4 and half4, in Metal aligned to 16 and 8, but llama.cpp and MPS don't keep to it. Kernels named _windfall do.
    for name in vectors vectors_windfall; do
    echo "define void @$name("'ptr addrspace(1) %a, ptr addrspace(1) %o, i32 %i) {'
    echo '  %n = zext i32 %i to i64'
    echo '  %p = getelementptr inbounds <4 x float>, ptr addrspace(1) %a, i64 %n'
    echo '  %v = load <4 x float>, ptr addrspace(1) %p, align 16'
    echo '  %d = fadd <4 x float> %v, %v'
    echo '  %q = getelementptr inbounds <4 x float>, ptr addrspace(1) %o, i64 %n'
    echo '  store <4 x float> %d, ptr addrspace(1) %q, align 16'
    echo '  %r = getelementptr inbounds <4 x half>, ptr addrspace(1) %a, i64 %n'
    echo '  %h = load <4 x half>, ptr addrspace(1) %r, align 8'
    echo '  %e = fadd <4 x half> %h, %h'
    echo '  store <4 x half> %e, ptr addrspace(1) %q, align 8'
    echo '  ret void'
    echo '}'
    done
    # a byte of a table of 2048 x 8, like llama.cpp's iq1s_grid
    echo "@grid = internal unnamed_addr addrspace(2) constant [2048 x i64] [$(seq 2048 | sed 's/.*/i64 72340172838076673&/' | paste -sd,)], align 8"
    echo 'define void @table(ptr addrspace(1) %a, ptr addrspace(1) %o, i32 %i) {'
    echo '  %n = zext i32 %i to i64'
    echo '  %p = getelementptr inbounds i32, ptr addrspace(1) %a, i64 %n'
    echo '  %x = load i32, ptr addrspace(1) %p, align 4'
    echo '  %y = and i32 %x, 2047'
    echo '  %m = zext i32 %y to i64'
    echo '  %b = and i64 %n, 7'
    echo '  %t = getelementptr inbounds [2048 x i64], ptr addrspace(2) @grid, i64 0, i64 %m'
    echo '  %u = getelementptr inbounds i8, ptr addrspace(2) %t, i64 %b'
    echo '  %v = load i8, ptr addrspace(2) %u, align 1'
    echo '  %w = zext i8 %v to i32'
    echo '  %q = getelementptr inbounds i32, ptr addrspace(1) %o, i64 %n'
    echo '  store i32 %w, ptr addrspace(1) %q, align 4'
    echo '  ret void'
    echo '}'
    # more loads under way than a warp's six scoreboards take, 32 each
    echo 'define void @many(ptr addrspace(1) %a, ptr addrspace(1) %o, i32 %i) {'
    echo '  %n = zext i32 %i to i64'
    for j in {0..219}; do
        echo "  %p$j = getelementptr inbounds i32, ptr addrspace(1) %a, i64 $((j * 37 + 5))"
        echo "  %q$j = getelementptr inbounds i32, ptr addrspace(1) %p$j, i64 %n"
        echo "  %v$j = load i32, ptr addrspace(1) %q$j, align 4"
    done
    echo '  %s0 = add i32 %v0, 0'
    for j in {1..219}; do
        echo "  %m$j = mul i32 %s$((j - 1)), %v$((220 - j))"
        echo "  %s$j = xor i32 %m$j, $j"
    done
    echo '  %q = getelementptr inbounds i32, ptr addrspace(1) %o, i64 %n'
    echo '  store i32 %s219, ptr addrspace(1) %q, align 4'
    echo '  ret void'
    echo '}'
    echo '!air.kernel = !{!1, !2, !3, !5, !9, !10, !11, !12}'
    echo '!12 = !{ptr @many, !0, !4}'
    echo '!11 = !{ptr @table, !0, !4}'
    echo '!10 = !{ptr @vectors_windfall, !0, !4}'
    echo '!9 = !{ptr @vectors, !0, !4}'
    echo '!0 = !{}'
    echo '!1 = !{ptr @row, !0, !4}'
    echo '!2 = !{ptr @plain, !0, !4}'
    echo '!3 = !{ptr @volatile, !0, !4}'
    echo '!5 = !{ptr @threadgroup, !0, !4}'
    grep -E '^!(4|6|7|8) = ' "$HERE/atomics.ll"
} > "$OUT/loads.ll"
"$BIN/llvm-as" "$OUT/loads.ll" -o "$OUT/loads.air"

expect() { # kernel, what to count in its code, how often
    local got
    "$ROOT/windfall-aco" --gfx sm86 --air "$OUT/loads.air" --kernel "$1" --local 32,1,1 --disasm -o "$OUT/k.paco" > "$OUT/$1.txt"
    got="$(grep -cE "$2" "$OUT/$1.txt" || true)"
    if [ "$got" = "$3" ]; then
        echo "$1, $2: PASS"
    else
        echo "$1, $2: FAIL, $got (want: $3)"
        FAILED=1
    fi
}
expect row 'ld\.global.*\.[us](8|16) ' 0      # the scale and 8 values: 2 pairs of words
expect row 'ld\.global.*weak\.b64 .*wr:' 4      # in two copies of the loop, of which one runs: the floats' address decides
expect row 'ld\.global.*weak\.b128 .*wr:' 2     # if they are aligned to 16 bytes, they come as whole vectors
expect row 'ld\.global.*weak\.b32 .*wr:' 8      # otherwise one by one
expect row 'i2f' 0 # small integers don't need the conversion unit
expect plain 'ld\.global.*weak\.b32 ' 2
expect plain 'cctl\.global' 2 # writes back, then empties
expect plain 'membar\.sc\.+gpu' 1
expect threadgroup 'cctl|membar\.sc\.+gpu' 0
expect threadgroup 'membar\.sc\.+cta' 1
expect volatile 'ld\.global.*strong\.gpu\.b32 ' 2
expect vectors '(ld|st)\.global.*\.b128 ' 0
expect vectors 'ld\.global.*weak\.b32 ' 4
expect vectors 'ld\.global.*weak\.b64 ' 2 # that hold the halves
expect vectors_windfall '(ld|st)\.global.*\.b128 ' 2
expect vectors_windfall '(ld|st)\.global.*\.b64 ' 2
expect many 'ld\.global.*weak\.b32 .*wr:' 220
expect many 'ld\.global.*weak\.b32 .*wt=000001 wr:0' 2 # the first one waits for its address, the 193rd for room
expect table 'ld\.global.*weak\.b32 ' 1 # the index
expect table 'ld\.global.*constant\.b32 ' 1 # the word with the byte
python3 - "$OUT/k.paco" <<'EOF' || FAILED=1
import struct, sys
data = open(sys.argv[1], "rb").read()
table = struct.pack("<2048Q", *(int(f"72340172838076673{i}") % 2**64 for i in range(1, 2049)))
assert data.endswith(table), "table: FAIL, not behind the code"
assert len(data) < len(table) + 2048, f"table: FAIL, {len(data)} bytes"
print("table, behind the code: PASS")
EOF
exit $FAILED
