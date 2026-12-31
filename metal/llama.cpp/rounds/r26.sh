#!/bin/bash
# SPDX-License-Identifier: MIT
# RX 580, third round: overlapping dispatches, 256 rows and buffer loads together. Automatic clocks, installs nothing.
# Usage: bash r26.sh PACKAGE_DIR LLAMA_DIR right|speed
W=$1; L=$2; PART=$3
O=~/llm-speed/r26; mkdir -p $O && cd "$L" || exit 1
B=$W/WindfallMetal.bundle
[ -d "$B" ] || { echo "no bundle in $W"; exit 1; }
M3=~/llama.cpp/models/Llama-3.2-3B-Instruct-Q4_K_M.gguf
M1=~/llama.cpp/llama-3.2-1b-q8_0.gguf
export WF_BUNDLE=$B GGML_METAL_DEVICE_NAME=Radeon GGML_METAL_SIMDGROUP_REDUCTION=1 GGML_METAL_SIMDGROUP_MM=1
export GGML_METAL_NO_RESIDENCY=1 GGML_METAL_MUL_MM_GCN=1
S=DYLD_INSERT_LIBRARIES=$HOME/pr221/bundle_shim.dylib
now="WINDFALL_CONCURRENT=0"
over="WINDFALL_CONCURRENT=1"
rows="$over GGML_METAL_MUL_MM_GCN=2"
buf="$rows WINDFALL_BUFFER_LOADS=1"
norm="$buf GGML_METAL_ADD_NORM=1"
licm="$buf WINDFALL_LICM=1"
early="$buf WINDFALL_EARLY=6"
hung() { if grep -aqE "WAIT for fence|never arrived" "$1"; then echo "CARD HUNG, stopping ($1)"; exit 1; fi; }
run() { # LOG PATTERN "SETTINGS" COMMAND...
  log=$O/$1; pat=$2; set_=$3; shift 3; echo "== $log"
  # shellcheck disable=SC2086
  env $S WINDFALL_KERNEL_CACHE=$O/cache $set_ "$@" > "$log" 2>&1 < /dev/null
  grep -aE "$pat" "$log"; hung "$log"
}
case $PART in
right)
  # shellcheck disable=SC2086
  env $buf "$W/windfall-metal-test" "$B" > $O/metal.txt 2>&1 < /dev/null; grep -aE "RESULT|FAIL" $O/metal.txt; hung $O/metal.txt
  for op in MUL_MAT FLASH_ATTN_EXT ROPE; do run ops-$op.txt "tests passed|FAIL" "$buf" build/bin/test-backend-ops test -o $op; done
  cmake --build build -j4 --target llama-perplexity > $O/build.log 2>&1 || { tail -20 $O/build.log; exit 1; }
  cat docs/build.md README.md > $O/text.txt
  for m in 3 1; do
    M=$M3; [ $m = 1 ] && M=$M1
    for v in now over rows buf norm; do
      run ppl-$m-$v.txt "Final estimate|failed" "${!v}" build/bin/llama-perplexity -m $M -ngl 99 -fa on -f $O/text.txt -c 2048 --chunks 8
    done
  done
  for n in 2500 6000 11000; do
    P="$(head -c $n docs/build.md)

In summary, this document explains"
    for v in now over over2 over3 buf buf2 norm; do
      s=${v%[0-9]}
      run text-$n-$v.log "failed" "${!s}" build/bin/llama-simple -m $M3 -ngl 99 -n 200 "$P"
      sed -n '/In summary, this document explains/,$p' $O/text-$n-$v.log | grep -avE "speed|time|decoded|perf|ggml_|WindfallMetal|shim" | md5
    done
  done ;;
speed)
  for t in a b; do for v in now over rows buf norm licm early; do
    run 3b-$v-$t.txt "\| +(pp|tg)|failed" "${!v}" build/bin/llama-bench -m $M3 -ngl 99 -lm none -fa on -p 512,4096 -n 128 -r 2
    run 1b-$v-$t.txt "\| +(pp|tg)|failed" "${!v}" build/bin/llama-bench -m $M1 -ngl 99 -lm none -fa on -p 512 -n 128 -r 3
  done; done ;;
*) echo "right or speed?"; exit 2 ;;
esac
echo "ROUND 26 $PART DONE"
