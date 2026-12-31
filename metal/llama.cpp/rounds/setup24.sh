#!/bin/bash
# SPDX-License-Identifier: MIT
# llama.cpp a1798ca with this folder's patch and kernels, in ~/llama-r24. Uses the CPU only. Usage: bash setup24.sh WINDFALL_COMMIT
set -e
U=https://raw.githubusercontent.com/geerlingguy/windfall/${1:?commit}/metal/llama.cpp
REV=a1798caa4710c4e0a59bdad63f2e8aae69e1b65f
[ -d ~/llama-r24/.git ] || git init -q ~/llama-r24
cd ~/llama-r24
git fetch -q --depth 1 https://github.com/ggml-org/llama.cpp $REV
git checkout -qf $REV
git clean -qfd ggml
mkdir -p ~/llm-speed/r24
curl -fsSL -o ~/llm-speed/r24/llama.patch $U/ggml-metal-device.patch
git apply ~/llm-speed/r24/llama.patch
for f in mul_mm_gcn fa_gcn mul_mm_wmma nvidia; do curl -fsSL -o ggml/src/ggml-metal/kernels/$f.metal $U/$f.metal; done
curl -fsSL -o ~/llm-speed/r24.sh $U/rounds/r24.sh
cmake -B build -DCMAKE_BUILD_TYPE=Release -DLLAMA_CURL=OFF -DGGML_METAL_EMBED_LIBRARY=ON > ~/llm-speed/r24/cmake.log 2>&1 || { tail -20 ~/llm-speed/r24/cmake.log; exit 1; }
cmake --build build -j4 --target llama-bench llama-simple test-backend-ops > ~/llm-speed/r24/build.log 2>&1 || { grep -m5 -A10 "error:" ~/llm-speed/r24/build.log; exit 1; }
ls -l build/bin/llama-bench build/bin/llama-simple build/bin/test-backend-ops
echo "ALL BUILT"
