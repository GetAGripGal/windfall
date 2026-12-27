#!/bin/sh
# SPDX-License-Identifier: MIT
# Makes metal_kernels.hpp, the Metal kernels that shared_test.cpp runs, with windfall-aco (aco/build.sh, built with NAK).
# Only needed after a change to the kernels or the compiler. Usage: nvidia/shaders/generate-metal.sh BUILD [LLVM_CONFIG]
# BUILD: aco/build.sh's directory
set -eu
here=$(cd "$(dirname "$0")" && pwd)
build=${1:?usage: generate-metal.sh BUILD [LLVM_CONFIG]}
config=${2:-llvm-config}
aco=$build/windfall-aco
as=$("$config" --bindir)/llvm-as
libs=$("$config" --libdir)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
"$as" "$here/positions.ll" -o "$work/positions.air"
"$as" "$here/../../aco/test/textures.ll" -o "$work/textures.air"
"$aco" --gfx sm86 --air "$work/positions.air" --kernel positions --local 8,5,3 --tg 0=480 -o "$work/kPositions"
"$aco" --gfx sm86 --builtin fill_buffer -o "$work/kFill"
"$aco" --gfx sm86 --builtin copy_bytes -o "$work/kCopy"
"$aco" --gfx sm86 --builtin copy_plane -o "$work/kPlane"
"$aco" --gfx sm86 --air "$work/textures.air" --kernel copy_2d --local 8,8,1 -o "$work/kReadWrite"
"$aco" --gfx sm86 --air "$work/textures.air" --kernel sample_arg --local 8,8,1 -o "$work/kSample"
cc -std=gnu11 -Wall -I"$here/../../aco" -I"$here/../../amdgpu" -c "$here/texture.c" -o "$work/texture.o"
# shellcheck disable=SC2046
c++ -o "$work/texture" "$work/texture.o" -Wl,--start-group "$build/libpaco.a" $(cat "$build/mesa.libs") -Wl,--end-group \
    -L"$libs" $("$config" --link-shared --libs) -Wl,-rpath,"$libs" -lexpat -lz -lpthread -lm
{
    echo '// SPDX-License-Identifier: MIT'
    echo '// Made by generate-metal.sh, do not edit: PACO files (amdgpu/paco.h) of Metal kernels for GA10x cards.'
    echo '#pragma once'
    echo '#include <cstdint>'
    echo 'namespace windfall::nvidia::metal {'
    for k in kPositions kFill kCopy kPlane kReadWrite kSample; do
        echo "constexpr uint32_t ${k}[] = {"
        od -An -v -tx4 -w32 "$work/$k" | sed 's/ \([0-9a-f]\{8\}\)/ 0x\1,/g; s/^ /    /'
        echo '};'
    done
    "$work/texture"
    echo '} // namespace windfall::nvidia::metal'
} > "$work/out.hpp"
mv "$work/out.hpp" "$here/metal_kernels.hpp"
echo "wrote $here/metal_kernels.hpp"
