#!/bin/bash
# SPDX-License-Identifier: MIT
# Host test of windfall_matmul16, after aco/build.sh: one matrix instruction a call, the inputs moved to lanes 0 to 15
# and 16 to 31 once however many calls use them, and an error on cards without it. No GPU needed.
# Usage: LLVM_CONFIG=llvm-config-21 aco/test/matmul.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="${WINDFALL_ACO_BUILD:-$HERE/../../build/windfall-aco}"
BIN="$("${LLVM_CONFIG:-llvm-config}" --bindir)"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
FAILED=0

H="<4 x half>"
{
    grep '^target' "$HERE/atomics.ll"
    echo "define <4 x float> @_Z17windfall_matmul16(<4 x float> %s, $H, $H, $H, $H, $H, $H, $H, $H, i32) noinline convergent {"
    echo "  ret <4 x float> %s"
    echo "}"
    echo 'define void @matmul(ptr addrspace(1) %b, i32 %i) {'
    echo '  %n = zext i32 %i to i64'
    args=
    for k in 0 1 2 3 4 5 6 7; do
        printf '  %%p%d = getelementptr inbounds [32 x %s], ptr addrspace(1) %%b, i64 %%n, i64 %d\n' "$k" "$H" "$k"
        printf '  %%v%d = load %s, ptr addrspace(1) %%p%d, align 8\n' "$k" "$H" "$k"
        args+=", $H %v$k"
    done
    sum=zeroinitializer
    for pick in 0 1 2 3 4 8 12 5; do # bits 0-1: which 16 lanes hold a, 2-3: b
        echo "  %s$pick = call <4 x float> @_Z17windfall_matmul16(<4 x float> $sum$args, i32 $pick)"
        sum="%s$pick"
    done
    echo "  store <4 x float> $sum, ptr addrspace(1) %p0, align 16"
    echo '  ret void'
    echo '}'
    # Nvidia's: 16 x 16 times 16 x 8 by a SIMD-group of 32
    echo "define <4 x float> @_Z19windfall_matmul16x8(<4 x float> %s, $H, $H, $H) noinline convergent {"
    echo "  ret <4 x float> %s"
    echo "}"
    echo 'define void @matmul8(ptr addrspace(1) %b, i32 %i) {'
    echo '  %n = zext i32 %i to i64'
    for k in 0 1 2 3; do
        printf '  %%p%d = getelementptr inbounds [32 x %s], ptr addrspace(1) %%b, i64 %%n, i64 %d\n' "$k" "$H" "$k"
        printf '  %%v%d = load %s, ptr addrspace(1) %%p%d, align 8\n' "$k" "$H" "$k"
    done
    echo "  %s = call <4 x float> @_Z19windfall_matmul16x8(<4 x float> zeroinitializer, $H %v0, $H %v1, $H %v2)"
    echo "  %t = call <4 x float> @_Z19windfall_matmul16x8(<4 x float> %s, $H %v0, $H %v1, $H %v3)"
    echo '  store <4 x float> %t, ptr addrspace(1) %p0, align 16'
    echo '  ret void'
    echo '}'
    cat <<'LL'
!air.kernel = !{!1, !5}
!5 = !{ptr @matmul8, !0, !2}
!0 = !{}
!1 = !{ptr @matmul, !0, !2}
!2 = !{!3, !4}
!3 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"b"}
!4 = !{i32 1, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"i"}
LL
} > "$OUT/matmul.ll"
"$BIN/llvm-as" "$OUT/matmul.ll" -o "$OUT/matmul.air"
compile() { "$ROOT/windfall-aco" --gfx "$1" --air "$OUT/matmul.air" --kernel "${3:-matmul}" --local "$2" --disasm -o "$OUT/k.paco" > "$OUT/code" 2>&1; }

if compile 11 64,1,1; then
    # 8 registers an input: a and b from lanes 16-31 and 48-63 (permlanex16), 32-47 and 48-63 (permlane64)
    got="$(grep -c 'v_wmma_f32_16x16x16_f16' "$OUT/code") $(grep -c 'v_permlanex16_b32' "$OUT/code") $(grep -c 'v_permlane64_b32' "$OUT/code")"
    if [ "$got" = "8 32 16" ]; then echo "matmul (GFX11): PASS"
    else echo "matmul (GFX11): FAIL, $got products and moves (want: 8 32 16)"; FAILED=1; fi
else
    echo "matmul (GFX11): FAIL"; tail -n 3 "$OUT/code"; FAILED=1
fi
refused() {
    if ! compile "$@" && grep -q 'matrix instructions' "$OUT/code"; then echo "${3:-matmul} (GFX$1, $2 threads) refused: PASS"
    else echo "${3:-matmul} (GFX$1, $2 threads) refused: FAIL"; FAILED=1; fi
}
refused 11 32,1,1
refused 8 64,1,1
refused 10 64,1,1
refused 12 64,1,1
refused 11 64,1,1 matmul8
if grep -q /libnak.a "$ROOT/mesa.libs"; then
    for sm in sm86 sm120; do
        refused "$sm" 64,1,1
        refused "$sm" 48,1,1 matmul8
        if compile "$sm" 64,1,1 matmul8 && [ "$(grep -c 'hmma.*16.*8.*16' "$OUT/code")" = 2 ]; then echo "matmul8 ($sm): PASS"
        else echo "matmul8 ($sm): FAIL"; tail -n 60 "$OUT/code"; FAILED=1; fi
    done
fi
exit "$FAILED"
