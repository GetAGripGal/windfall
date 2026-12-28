# SPDX-License-Identifier: MIT
# One round of speed tests on the Pi; goes away before the pull request.
cd ~/llama-wmma && mkdir -p ~/llm-speed/r17 || exit 1
O=~/llm-speed/r17
W=$HOME/claude-builds/windfall/build/pkg-230544c/windfall-pi5
M3=../llama.cpp/models/Llama-3.2-3B-Instruct-Q4_K_M.gguf
M1=../llama.cpp/llama-3.2-1b-q8_0.gguf
export WF_BUNDLE=$W/WindfallMetal.bundle
export GGML_METAL_DEVICE_NAME=Radeon GGML_METAL_SIMDGROUP_REDUCTION=1 GGML_METAL_SIMDGROUP_MM=1
export GGML_METAL_NO_RESIDENCY=1 GGML_METAL_BF16=1 GGML_METAL_MUL_MM_WMMA=1
S=DYLD_INSERT_LIBRARIES=$HOME/pr221/bundle_shim.dylib
ALL="WINDFALL_EARLY=16 WINDFALL_QUICK=1 WINDFALL_KEEP=1"
hung() { if grep -aqE "WAIT for fence|never arrived" "$1"; then echo "CARD HUNG, stopping"; exit 1; fi; }
echo "== metal test"
env $ALL $W/windfall-metal-test $W/WindfallMetal.bundle > $O/0-metal-test.txt 2>&1 < /dev/null
grep -aE "RESULT|FAIL|small uploads" $O/0-metal-test.txt
hung $O/0-metal-test.txt
echo "== text"
env $S ./build2/bin/llama-simple -m $M3 -ngl 99 -n 200 "The history of the Raspberry Pi began" > $O/1-text-none.txt 2> $O/1-text-none.log < /dev/null
hung $O/1-text-none.log
env $S $ALL ./build2/bin/llama-simple -m $M3 -ngl 99 -n 200 "The history of the Raspberry Pi began" > $O/1-text-all.txt 2> $O/1-text-all.log < /dev/null
hung $O/1-text-all.log
cmp $O/1-text-none.txt $O/1-text-all.txt && wc -c $O/1-text-all.txt
echo "== matrix tests"
env $S $ALL ./build2/bin/test-backend-ops test -o MUL_MAT -b MTL0 > $O/2-mulmat-all.txt 2>&1 < /dev/null
grep -a "tests passed" $O/2-mulmat-all.txt
hung $O/2-mulmat-all.txt
run() {
  log=$O/$1; model=$2; shift 2; echo "== $log"
  env $S "$@" ./build2/bin/llama-bench -m $model -ngl 99 -lm none -fa on -p 0 -n 128 -r 2 > "$log" 2>&1 < /dev/null
  grep -aE "\| +(pp|tg)|failed to compile|SUBMITS (last|calls)" "$log"
  hung "$log"
}
P=WINDFALL_PROFILE=submits
run 3-3b-submits-none.txt $M3 $P
run 3-3b-submits-all.txt $M3 $P $ALL
for t in a b c; do
  run 4-3b-none-$t.txt $M3 WINDFALL_EARLY=0
  run 4-3b-early-$t.txt $M3 WINDFALL_EARLY=16
  run 4-3b-keep-$t.txt $M3 WINDFALL_KEEP=1
  run 4-3b-quick-$t.txt $M3 WINDFALL_QUICK=1
  run 4-3b-all-$t.txt $M3 $ALL
  run 4-3b-allq4-$t.txt $M3 $ALL GGML_METAL_MUL_MV_GCN=q4_K:4_0
  run 5-1b-none-$t.txt $M1 WINDFALL_EARLY=0
  run 5-1b-all-$t.txt $M1 $ALL
done
echo "ROUND 17 DONE"
