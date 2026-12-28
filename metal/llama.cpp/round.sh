# SPDX-License-Identifier: MIT
# The handler thread's waits: before master was merged (old), merged (mid), with the fix (new). Usage: r23.sh NEW
cd ~/llama-wmma && mkdir -p ~/llm-speed/r23 || exit 1
O=~/llm-speed/r23
B=$HOME/claude-builds/windfall/build
[ -d $B/pkg-$1/windfall-pi5/WindfallMetal.bundle ] || { echo "no package pkg-$1"; exit 1; }
M3=../llama.cpp/models/Llama-3.2-3B-Instruct-Q4_K_M.gguf
M1=../llama.cpp/llama-3.2-1b-q8_0.gguf
export GGML_METAL_DEVICE_NAME=Radeon GGML_METAL_SIMDGROUP_REDUCTION=1 GGML_METAL_SIMDGROUP_MM=1
export GGML_METAL_NO_RESIDENCY=1 GGML_METAL_BF16=1 GGML_METAL_MUL_MM_WMMA=1
S=DYLD_INSERT_LIBRARIES=$HOME/pr221/bundle_shim.dylib
old=WF_BUNDLE=$B/pkg-720e7d4/windfall-pi5/WindfallMetal.bundle
mid=WF_BUNDLE=$B/pkg-9a0c10d/windfall-pi5/WindfallMetal.bundle
new=WF_BUNDLE=$B/pkg-$1/windfall-pi5/WindfallMetal.bundle
hung() { if grep -aqE "WAIT for fence|never arrived" "$1"; then echo "CARD HUNG, stopping"; exit 1; fi; }
uptime; ps -Aro pcpu,comm | head -4
echo "== metal test"
W=$B/pkg-$1/windfall-pi5
$W/windfall-metal-test $W/WindfallMetal.bundle > $O/0-metal-test.txt 2>&1 < /dev/null
grep -aE "RESULT|FAIL|small uploads" $O/0-metal-test.txt; hung $O/0-metal-test.txt
for t in a b c; do for v in old mid new; do
  eval b=\$$v; uptime
  log=$O/1-handlers-$v-$t.txt; echo "== $log"
  env $S $b ~/llm-speed/r22/test_handlers Radeon > $log 2>&1 < /dev/null
  grep -aE "FAIL|median|[0-9] failed" $log; hung $log
  for m in 3b 1b; do
    model=$M3; [ $m = 1b ] && model=$M1
    log=$O/2-$m-$v-$t.txt; echo "== $log"
    env $S $b ./build2/bin/llama-bench -m $model -ngl 99 -lm none -fa on -p 512 -n 128 -r 2 > $log 2>&1 < /dev/null
    grep -aE "\| +(pp|tg)|failed" $log; hung $log
  done
done; done
uptime
echo "ROUND 23 DONE"
