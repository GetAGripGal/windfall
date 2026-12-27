#!/bin/sh
# SPDX-License-Identifier: MIT
# Makes metal_kernels.hpp, the Metal kernels that shared_test.cpp runs, with windfall-aco (aco/build.sh, built with NAK).
# Only needed after a change to the kernels or the compiler. Usage: nvidia/shaders/generate-metal.sh WINDFALL_ACO [LLVM_AS]
set -eu
here=$(cd "$(dirname "$0")" && pwd)
aco=${1:?usage: generate-metal.sh WINDFALL_ACO [LLVM_AS]}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
"${2:-llvm-as}" "$here/positions.ll" -o "$work/positions.air"
"$aco" --gfx sm86 --air "$work/positions.air" --kernel positions --local 8,5,3 --tg 0=480 -o "$work/kPositions"
"$aco" --gfx sm86 --builtin fill_buffer -o "$work/kFill"
"$aco" --gfx sm86 --builtin copy_bytes -o "$work/kCopy"
{
    echo '// SPDX-License-Identifier: MIT'
    echo '// Made by generate-metal.sh, do not edit: PACO files (amdgpu/paco.h) of Metal kernels for GA10x cards.'
    echo '#pragma once'
    echo '#include <cstdint>'
    echo 'namespace windfall::nvidia::metal {'
    for k in kPositions kFill kCopy; do
        echo "constexpr uint32_t ${k}[] = {"
        od -An -v -tx4 -w32 "$work/$k" | sed 's/ \([0-9a-f]\{8\}\)/ 0x\1,/g; s/^ /    /'
        echo '};'
    done
    echo '} // namespace windfall::nvidia::metal'
} > "$work/out.hpp"
mv "$work/out.hpp" "$here/metal_kernels.hpp"
echo "wrote $here/metal_kernels.hpp"
