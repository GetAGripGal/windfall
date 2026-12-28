# SPDX-License-Identifier: MIT
# How well each set of matrix kernels predicts a known text (lower perplexity is better; correct kernels nearly agree). If the card hangs: save its registers, stop our own program, end the round.
cd ~/llama-wmma && mkdir -p ~/llm-speed/r21 || exit 1
O=~/llm-speed/r21
W=$HOME/claude-builds/windfall/build/pkg-720e7d4/windfall-pi5
M3=../llama.cpp/models/Llama-3.2-3B-Instruct-Q4_K_M.gguf
Q=../llama.cpp/models/Qwen4-35B-A3B-UD-IQ2_XXS-00001-of-00002.gguf
export WF_BUNDLE=$W/WindfallMetal.bundle
export GGML_METAL_DEVICE_NAME=Radeon GGML_METAL_SIMDGROUP_REDUCTION=1 GGML_METAL_SIMDGROUP_MM=1
export GGML_METAL_NO_RESIDENCY=1 GGML_METAL_BF16=1
S=DYLD_INSERT_LIBRARIES=$HOME/pr221/bundle_shim.dylib
# watch NAME LIMIT COMMAND...: output in NAME.txt, messages in NAME.log, free memory every 5 s in NAME.mem
watch() {
  n=$O/$1; limit=$2; shift 2; echo "== $n"
  env $S "$@" > $n.txt 2> $n.log < /dev/null &
  pid=$!; t=0
  while kill -0 $pid 2>/dev/null; do
    sleep 5; t=$((t + 5))
    echo "$t s: $(date +%T) $(vm_stat | grep -E "free|wired|compressor:" | tr -s " \n" " ")" >> $n.mem
    if grep -aqE "WAIT for fence|never arrived" $n.log || [ $t -ge $limit ]; then
      echo "STOPPED after $t s: the card hung, or the time ran out"
      sudo -n /usr/local/windfall/pectin-amdgpu gfx-status > $O/gfx-status-1.txt 2>&1 < /dev/null
      sleep 3
      sudo -n /usr/local/windfall/pectin-amdgpu gfx-status > $O/gfx-status-2.txt 2>&1 < /dev/null
      cat $O/gfx-status-1.txt; diff $O/gfx-status-1.txt $O/gfx-status-2.txt
      tail -20 $n.log; kill $pid; exit 1
    fi
  done
  wait $pid; echo "exit $?, $t s"
  grep -aE "\| +(pp|tg)|Final estimate|^\[1\]|failed" $n.txt $n.log
}
P="./build2/bin/llama-perplexity -f README.md -c 512"
R="-ngl 99 -fa off"
QO="-m $Q $R -ot per_layer_token_embd=CPU --no-op-offload"
watch 1-3b-cpu 900 $P -m $M3 -dev none -ngl 0 --chunks 3
watch 2-3b-stock 900 $P -m $M3 $R --chunks 3
watch 3-3b-gcn 900 GGML_METAL_MUL_MM_GCN=1 $P -m $M3 $R --chunks 3
watch 4-3b-wmma 900 GGML_METAL_MUL_MM_WMMA=1 $P -m $M3 $R --chunks 3
watch 5-qwen4-stock 900 $P $QO
watch 6-qwen4-gcn 900 GGML_METAL_MUL_MM_GCN=1 $P $QO
watch 7-qwen4-wmma 900 GGML_METAL_MUL_MM_WMMA=1 $P $QO
echo "ROUND 21 DONE"
