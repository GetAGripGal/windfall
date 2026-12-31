#!/bin/bash
# SPDX-License-Identifier: MIT
# RX 580: attention kernel (fa_gcn.metal), buffer loads and loop-invariant loads, one by one. Automatic clocks, installs nothing.
# Usage: bash r24.sh PACKAGE_DIR LLAMA_DIR [checks|text|speed|profile]   (LLAMA_DIR: patched checkout with its build in build/)
W=$1; L=$2; PART=${3:-checks}
O=~/llm-speed/r24; mkdir -p $O && cd "$L" || exit 1
B=$W/WindfallMetal.bundle
[ -d "$B" ] || { echo "no bundle in $W"; exit 1; }
M3=~/llama.cpp/models/Llama-3.2-3B-Instruct-Q4_K_M.gguf
M1=~/llama.cpp/llama-3.2-1b-q8_0.gguf
export WF_BUNDLE=$B GGML_METAL_DEVICE_NAME=Radeon GGML_METAL_SIMDGROUP_REDUCTION=1 GGML_METAL_SIMDGROUP_MM=1
export GGML_METAL_NO_RESIDENCY=1 GGML_METAL_MUL_MM_GCN=1
S=DYLD_INSERT_LIBRARIES=$HOME/pr221/bundle_shim.dylib
base="GGML_METAL_FA_GCN=0"
fa="GGML_METAL_FA_GCN=1"
buf="$fa WINDFALL_BUFFER_LOADS=1"
licm="$fa WINDFALL_LICM=1"
all="$fa WINDFALL_BUFFER_LOADS=1 WINDFALL_LICM=1"
chunk="$fa GGML_METAL_CHUNK=48"
norm="$fa GGML_METAL_ADD_NORM=1"
hung() { if grep -aqE "WAIT for fence|never arrived" "$1"; then echo "CARD HUNG, stopping ($1)"; exit 1; fi; }
run() { # LOG PATTERN SETTINGS COMMAND...
  log=$O/$1; pat=$2; set_=$3; shift 3; echo "== $log"
  mkdir -p $O/cache-${v:-all}
  env $S $set_ WINDFALL_KERNEL_CACHE=$O/cache-${v:-all} "$@" > "$log" 2>&1 < /dev/null
  grep -aE "$pat" "$log"; hung "$log"
}
case $PART in
checks)
  for v in all; do
    env ${!v} "$W/windfall-metal-test" "$B" > $O/0-metal-$v.txt 2>&1 < /dev/null; grep -aE "RESULT|FAIL" $O/0-metal-$v.txt; hung $O/0-metal-$v.txt
  done
  for op in FLASH_ATTN_EXT MUL_MAT; do run 1-$op-all.txt "tests passed|FAIL" "$all" build/bin/test-backend-ops test -o $op; done
  for v in base fa all; do
    run 2-text-$v.log "failed" "${!v}" build/bin/llama-simple -m $M3 -ngl 99 -n 150 "The history of the Raspberry Pi began"
    grep -a "The history" -A12 $O/2-text-$v.log | head -14
  done ;;
text) # prompts long enough for the attention kernel, about 700 and 3000 tokens
  for n in 2500 11000; do
    P="$(head -c $n docs/build.md)

In summary, this document explains"
    for v in base fa all; do
      run 5-text-$n-$v.log "failed|error" "${!v}" build/bin/llama-simple -m $M3 -ngl 99 -n 120 "$P"
      grep -ac "flash_attn_ext_gcn" $O/5-text-$n-$v.log
      grep -a "In summary, this document explains" -A12 $O/5-text-$n-$v.log | head -14
    done
  done ;;
speed)
  for t in a b; do for v in base fa buf licm all chunk norm; do
    run 3-3b-$v-$t.txt "\| +(pp|tg)|failed" "${!v}" build/bin/llama-bench -m $M3 -ngl 99 -lm none -fa on -p 512,4096 -n 128 -r 2
    run 3-1b-$v-$t.txt "\| +(pp|tg)|failed" "${!v}" build/bin/llama-bench -m $M1 -ngl 99 -lm none -fa on -p 512 -n 128 -r 2
  done; done ;;
profile)
  for v in base all; do
    run 4-tg-$v.txt "%|ms|\| +tg" "${!v} WINDFALL_PROFILE=gpu" build/bin/llama-bench -m $M3 -ngl 99 -lm none -fa on -p 0 -n 32 -r 1
    run 4-pp-$v.txt "%|ms|\| +pp" "${!v} WINDFALL_PROFILE=gpu" build/bin/llama-bench -m $M3 -ngl 99 -lm none -fa on -p 4096 -n 0 -r 1
    run 4-submits-$v.txt "SUBMITS|\| +tg" "${!v} WINDFALL_PROFILE=submits" build/bin/llama-bench -m $M3 -ngl 99 -lm none -fa on -p 0 -n 128 -r 1
  done ;;
esac
echo "ROUND 24 $PART DONE"
