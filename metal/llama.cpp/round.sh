# SPDX-License-Identifier: MIT
# Qwen4 texts from a long prompt on the Pi: seven tokens were too few for the matrix kernels. If the card hangs: save its registers, stop our own program, end the round.
cd ~/llama-wmma && mkdir -p ~/llm-speed/r20 || exit 1
O=~/llm-speed/r20
W=$HOME/claude-builds/windfall/build/pkg-720e7d4/windfall-pi5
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
  grep -aE "\| +(pp|tg)|eval time|failed" $n.txt $n.log
}
head -c 6000 README.md > $O/prompt.txt
text() {
  name=$1; shift
  watch $name 600 "$@" ./build2/bin/llama-completion -m $Q -ngl 99 -fa off -ot per_layer_token_embd=CPU --no-op-offload \
    -c 4096 -n 200 --temp 0 --seed 1 -no-cnv --no-display-prompt -f $O/prompt.txt
}
text 1-text-wmma GGML_METAL_MUL_MM_WMMA=1
text 2-text-gcn GGML_METAL_MUL_MM_GCN=1
text 3-text-wmma GGML_METAL_MUL_MM_WMMA=1
cmp $O/1-text-wmma.txt $O/3-text-wmma.txt && echo "BOTH WMMA TEXTS IDENTICAL"
cmp $O/1-text-wmma.txt $O/2-text-gcn.txt && echo "WMMA AND GCN TEXTS IDENTICAL"
echo "ROUND 20 DONE"
