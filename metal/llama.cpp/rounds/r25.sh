#!/bin/bash
# SPDX-License-Identifier: MIT
# RX 580, second round: where a token's time goes between kernels, overlapping dispatches, 256 rows at a time, and the
# kernels' AIR for work without the card. Automatic clocks, installs nothing.
# Usage: bash r25.sh PACKAGE_DIR LLAMA_DIR submits|overlap|rows|air
W=$1; L=$2; PART=$3
O=~/llm-speed/r25; mkdir -p $O && cd "$L" || exit 1
B=$W/WindfallMetal.bundle
[ -d "$B" ] || { echo "no bundle in $W"; exit 1; }
M3=~/llama.cpp/models/Llama-3.2-3B-Instruct-Q4_K_M.gguf
M1=~/llama.cpp/llama-3.2-1b-q8_0.gguf
export WF_BUNDLE=$B GGML_METAL_DEVICE_NAME=Radeon GGML_METAL_SIMDGROUP_REDUCTION=1 GGML_METAL_SIMDGROUP_MM=1
export GGML_METAL_NO_RESIDENCY=1 GGML_METAL_MUL_MM_GCN=1
S=DYLD_INSERT_LIBRARIES=$HOME/pr221/bundle_shim.dylib
hung() { if grep -aqE "WAIT for fence|never arrived" "$1"; then echo "CARD HUNG, stopping ($1)"; exit 1; fi; }
run() { # LOG PATTERN "SETTINGS" COMMAND...
  log=$O/$1; pat=$2; set_=$3; shift 3; echo "== $log"
  env $S WINDFALL_KERNEL_CACHE=$O/cache $set_ "$@" > "$log" 2>&1 < /dev/null
  grep -aE "$pat" "$log"; hung "$log"
}
bench=build/bin/llama-bench
case $PART in
submits)
  for m in 3 1; do
    M=$M3; [ $m = 1 ] && M=$M1
    run submits-$m.txt "SUBMITS last|\| +tg" "WINDFALL_PROFILE=submits" $bench -m $M -ngl 99 -lm none -fa on -p 0 -n 64 -r 1
    grep -a "SUBMITS " $O/submits-$m.txt | tail -34
    run stats-$m.txt "commits|fence waits|\| +tg" "WINDFALL_STATS=1" $bench -m $M -ngl 99 -lm none -fa on -p 0 -n 64 -r 1
  done ;;
overlap) # SKIP: 1 doesn't wait for the kernel before, 2 doesn't empty the caches, 3 both
  P="$(head -c 2500 docs/build.md)

In summary, this document explains"
  for v in 0:3 1:1 1:2 1:3; do
    s="WINDFALL_CONCURRENT=${v%:*} WINDFALL_CONCURRENT_SKIP=${v#*:}"
    for t in a b; do
      run text-$v-$t.log "failed|error" "$s" build/bin/llama-simple -m $M3 -ngl 99 -n 120 "$P"
      grep -a "In summary, this document explains" -A12 $O/text-$v-$t.log | md5
      run bench-$v-$t.txt "\| +(pp|tg)" "$s" $bench -m $M3 -ngl 99 -lm none -fa on -p 512 -n 128 -r 2
    done
    grep -a "In summary, this document explains" -A12 $O/text-$v-a.log | head -8
  done ;;
rows)
  for t in a b; do for g in 1 2; do
    run rows-$g-$t.txt "\| +(pp|tg)" "GGML_METAL_MUL_MM_GCN=$g" $bench -m $M3 -ngl 99 -lm none -fa on -p 512,4096 -n 0 -r 2
    run rows1b-$g-$t.txt "\| +(pp|tg)" "GGML_METAL_MUL_MM_GCN=$g" $bench -m $M1 -ngl 99 -lm none -fa on -p 512 -n 0 -r 2
  done; done ;;
air)
  mkdir -p $O/air
  for k in mul_m flash_attn_ext rms_norm rope_norm; do for m in $M3 $M1; do
    run air-$k.txt "failed" "WINDFALL_DUMP=$k WINDFALL_DUMP_AIR=$O/air" $bench -m $m -ngl 99 -lm none -fa on -p 128 -n 2 -r 1
  done; done
  tar -czf $O/air.tar.gz -C $O air; ls -l $O/air $O/air.tar.gz ;;
*) echo "submits, overlap, rows or air?"; exit 2 ;;
esac
echo "ROUND 25 $PART DONE"
