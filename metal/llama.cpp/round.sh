# SPDX-License-Identifier: MIT
# PR 262 merged with the new completion handler thread (new), against the version before that merge (old).
cd ~/llama-wmma && mkdir -p ~/llm-speed/r22 || exit 1
O=~/llm-speed/r22
B=$HOME/claude-builds/windfall/build
N=$B/pkg-fbb3a58/windfall-pi5
M3=../llama.cpp/models/Llama-3.2-3B-Instruct-Q4_K_M.gguf
M1=../llama.cpp/llama-3.2-1b-q8_0.gguf
export GGML_METAL_DEVICE_NAME=Radeon GGML_METAL_SIMDGROUP_REDUCTION=1 GGML_METAL_SIMDGROUP_MM=1
export GGML_METAL_NO_RESIDENCY=1 GGML_METAL_BF16=1 GGML_METAL_MUL_MM_WMMA=1
S=DYLD_INSERT_LIBRARIES=$HOME/pr221/bundle_shim.dylib
new=WF_BUNDLE=$N/WindfallMetal.bundle
old=WF_BUNDLE=$B/pkg-720e7d4/windfall-pi5/WindfallMetal.bundle
hung() { if grep -aqE "WAIT for fence|never arrived" "$1"; then echo "CARD HUNG, stopping"; exit 1; fi; }
echo "== metal test"
$N/windfall-metal-test $N/WindfallMetal.bundle > $O/0-metal-test.txt 2>&1 < /dev/null
grep -aE "RESULT|FAIL|small uploads" $O/0-metal-test.txt; hung $O/0-metal-test.txt
echo "== handlers"
curl -fsS -o $O/test_handlers.m https://raw.githubusercontent.com/geerlingguy/windfall/fbb3a58/metal/test_handlers.m
clang -O2 -fobjc-arc -framework Metal -framework Foundation -framework CoreGraphics $O/test_handlers.m -o $O/test_handlers || exit 1
for t in a b; do
  env $S $new $O/test_handlers Radeon > $O/1-handlers-$t.txt 2>&1 < /dev/null
  cat $O/1-handlers-$t.txt; hung $O/1-handlers-$t.txt
done
echo "== text"
for v in old new; do
  eval b=\$$v
  env $S $b ./build2/bin/llama-simple -m $M3 -ngl 99 -n 200 "The history of the Raspberry Pi began" > $O/2-text-$v.txt 2> $O/2-text-$v.log < /dev/null
  hung $O/2-text-$v.log
done
cmp $O/2-text-old.txt $O/2-text-new.txt && echo "TEXTS IDENTICAL" && wc -c $O/2-text-new.txt
for t in a b c; do for v in old new; do for m in 3b 1b; do
  eval b=\$$v; model=$M3; [ $m = 1b ] && model=$M1
  log=$O/3-$m-$v-$t.txt; echo "== $log"
  env $S $b ./build2/bin/llama-bench -m $model -ngl 99 -lm none -fa on -p 512 -n 128 -r 2 > $log 2>&1 < /dev/null
  grep -aE "\| +(pp|tg)|failed" $log; hung $log
done; done; done
echo "ROUND 22 DONE"
