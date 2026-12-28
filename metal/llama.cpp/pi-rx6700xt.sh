# SPDX-License-Identifier: MIT
# LLM benchmarks on the RX 6700 XT with the installed driver. Same settings as rx9070xt-pi/llm.sh, except
# for the prompt kernel and the 13 expert layers that IQ3_XXS needs on the CPU with 12 GB.
cd ~/llama-wmma && mkdir -p ~/rx6700xt-bench/desk-off || exit 1
O=~/rx6700xt-bench
M=../llama.cpp/models
M3=$M/Llama-3.2-3B-Instruct-Q4_K_M.gguf
M1=../llama.cpp/llama-3.2-1b-q8_0.gguf
export GGML_METAL_DEVICE_NAME=Radeon GGML_METAL_SIMDGROUP_REDUCTION=1 GGML_METAL_SIMDGROUP_MM=1
export GGML_METAL_NO_RESIDENCY=1 GGML_METAL_BF16=1
# bench NAME ARGS...: output in NAME.txt; ends the round if the card hangs or another card answers
bench() {
  n=$O/$1.txt; shift
  [ -e "$n" ] && { echo "$n exists already"; exit 1; }
  echo "== $n $(date +%T)"
  env "$@" > "$n" 2>&1 < /dev/null
  echo "exit $? $(date +%T)"
  grep -aE "\| +(pp|tg)|GPU name|failed|Final estimate" "$n"
  if grep -aqE "WAIT for fence|never arrived" "$n"; then echo "CARD HUNG, stopping"; exit 1; fi
  case $n in *ppl*) return;; esac # llama-perplexity does not print the card's name
  grep -aqE "GPU name.*6700" "$n" || { echo "not on the RX 6700 XT, stopping"; exit 1; }
}
L="./build2/bin/llama-bench"
F="-ngl 99 -lm none -fa on"
Q="-lm mmap -ngl 99 -fa 0 -ot per_layer_token_embd=CPU -nopo 1"
QM=$M/Qwen4-35B-A3B-UD
case $1 in
llama)
  uptime; ps -Aro pcpu,comm | head -4
  for k in 0 1 2; do
    bench 3b-gcn$k GGML_METAL_MUL_MM_GCN=$k $L -m $M3 $F -p 512 -n 0 -r 3
    bench 1b-gcn$k GGML_METAL_MUL_MM_GCN=$k $L -m $M1 $F -p 512 -n 0 -r 3
  done;;
llama-full) # llama-full GCN3B GCN1B: the fastest value of each model
  [ $# = 3 ] || { echo "llama-full GCN3B GCN1B"; exit 1; }
  bench 3b-full GGML_METAL_MUL_MM_GCN=$2 $L -m $M3 $F -p 512,4096 -n 128 -pg 4096,128 -r 3
  bench 1b-full GGML_METAL_MUL_MM_GCN=$3 $L -m $M1 $F -p 512 -n 128 -r 3;;
qwen) # the first run of a model only fills the memory
  for i in 1 2 3; do bench qwen-iq2xxs-$i $L -m $QM-IQ2_XXS-00001-of-00002.gguf $Q -p 512 -n 32 -r 3; done
  bench qwen-iq2xxs-gcn2 GGML_METAL_MUL_MM_GCN=2 $L -m $QM-IQ2_XXS-00001-of-00002.gguf $Q -p 512 -n 32 -r 3
  for i in 1 2; do bench qwen-iq1m-$i $L -m $QM-IQ1_M-00001-of-00002.gguf $Q -p 512 -n 128 -r 1; done
  for i in 1 2; do bench qwen-iq3xxs-$i $L -m $QM-IQ3_XXS-00001-of-00002.gguf $Q -ncmoe 13 -p 512 -n 128 -r 1; done;;
accuracy) # lower perplexity is better; right results nearly agree (3B on the W7700 and the CPU: 6.667 to 6.671)
  P="./build2/bin/llama-perplexity -f README.md -c 512 -ngl 99 -fa off"
  bench ppl-3b-gcn2 GGML_METAL_MUL_MM_GCN=2 $P -m $M3 --chunks 3
  bench ppl-qwen-iq2xxs $P -m $QM-IQ2_XXS-00001-of-00002.gguf -ot per_layer_token_embd=CPU --no-op-offload;;
overlap) # trial: overlapping dispatches are off by default on this card. Speed, then accuracy
  for c in 0 1 0 1; do
    i=$((${i:-0} + 1))
    bench overlap-3b-$i-c$c WINDFALL_CONCURRENT=$c GGML_METAL_MUL_MM_GCN=2 $L -m $M3 $F -p 512 -n 128 -r 3
  done
  bench overlap-ppl-3b WINDFALL_CONCURRENT=1 GGML_METAL_MUL_MM_GCN=2 ./build2/bin/llama-perplexity -f README.md -c 512 -ngl 99 -fa off -m $M3 --chunks 3;;
qwen-off) # IQ2_XXS and IQ3_XXS need the whole card: `windfall desktop off` and a restart first
  O=$O/desk-off
  for i in 1 2 3; do bench qwen-iq2xxs-$i $L -m $QM-IQ2_XXS-00001-of-00002.gguf $Q -p 512 -n 32 -r 3; done
  bench qwen-iq2xxs-tg128 $L -m $QM-IQ2_XXS-00001-of-00002.gguf $Q -p 512 -n 128 -r 3
  bench qwen-iq2xxs-gcn2 GGML_METAL_MUL_MM_GCN=2 $L -m $QM-IQ2_XXS-00001-of-00002.gguf $Q -p 512 -n 32 -r 3
  bench qwen-iq2xxs-overlap WINDFALL_CONCURRENT=1 $L -m $QM-IQ2_XXS-00001-of-00002.gguf $Q -p 512 -n 32 -r 3
  P="./build2/bin/llama-perplexity -f README.md -c 512 -ngl 99 -fa off -ot per_layer_token_embd=CPU --no-op-offload"
  bench ppl-qwen $P -m $QM-IQ2_XXS-00001-of-00002.gguf # on the W7700: 3.156 to 3.174
  bench ppl-qwen-overlap WINDFALL_CONCURRENT=1 $P -m $QM-IQ2_XXS-00001-of-00002.gguf
  for i in 1 2; do bench qwen-iq3xxs-$i $L -m $QM-IQ3_XXS-00001-of-00002.gguf $Q -ncmoe 13 -p 512 -n 128 -r 1; done;;
last) # what did not fit before: perplexity with one sequence at a time, IQ3_XXS with more expert layers on the CPU
  O=$O/desk-off
  P="./build2/bin/llama-perplexity -f README.md -c 512 -b 512 -ngl 99 -fa off -ot per_layer_token_embd=CPU --no-op-offload"
  for c in 0 1; do bench ppl-qwen-b512-c$c WINDFALL_CONCURRENT=$c $P -m $QM-IQ2_XXS-00001-of-00002.gguf; done
  for m in 15 17; do bench qwen-iq3xxs-ncmoe$m $L -m $QM-IQ3_XXS-00001-of-00002.gguf $Q -ncmoe $m -p 512 -n 32 -r 1; done;;
*) echo "llama, llama-full GCN3B GCN1B, qwen, qwen-off, accuracy, overlap or last"; exit 1;;
esac
echo "$1 DONE"; uptime
