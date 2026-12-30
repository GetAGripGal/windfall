# llama.cpp on Polaris cards

llama.cpp's Metal backend opens the system default GPU (V3D on Pectin) and
enables its SIMD-group kernels only for Apple7 or Metal 3 family devices.
`ggml-metal-device.patch` (against llama.cpp master, December 2026) adds these
environment variables:

- `GGML_METAL_DEVICE_NAME=<text>`: use the first Metal device whose name
  contains the text, for example `RX 460`.
  Several, separated by commas, are one device each, in that order: see [Multi-GPU acceleration](#multi-gpu-acceleration).
- `GGML_METAL_SIMDGROUP_REDUCTION=1`: use the kernels that need 32-wide
  `simd_*` operations, which WindfallMetal provides.
- `GGML_METAL_SIMDGROUP_MM=1`: use the matrix-matrix kernels (`kernel_mul_mm_*`,
  flash attention) that need 8x8 `simdgroup_matrix` operations. WindfallMetal
  spreads each matrix over a 32-lane SIMD-group as Apple GPUs do and multiplies
  through subgroup shuffles. Without it, prompts run through matrix-vector
  kernels one row at a time.
- `GGML_METAL_BF16=1`: use the `bfloat` kernels. A model with BF16 weights needs it, or llama.cpp multiplies those on the
  CPU: Qwen4 35B A3B UD-IQ2_XXS writes 87 tokens per second with it on an RX 9070 XT, 29 without
  (being rechecked, [issue 382](https://github.com/geerlingguy/windfall/issues/382)).
- `GGML_METAL_MUL_MM_GCN=1`: with `GGML_METAL_SIMDGROUP_MM=1`, multiply Q4_K, Q6_K and Q8_0
  weights with `mul_mm_gcn.metal`, written for GCN's 64-lane waves instead of
  8x8 `simdgroup_matrix` operations. Other types, and rows whose length isn't a
  multiple of 256, keep the stock kernels. `mm_bench.m` times the kernel alone
  and checks its products. `=2` takes 256 rows at a time instead of 128, which
  is faster on an RX 6700 XT (prompts of Llama 3.2 3B Q4_K_M: 1178 against 1061
  tokens per second); on Polaris only `=1` has been measured.
- `GGML_METAL_MUL_MM_WMMA=1`: with `GGML_METAL_SIMDGROUP_MM=1`, multiply every quantized type with `mul_mm_wmma.metal`,
  which uses the 16x16 matrix instruction of RDNA3 cards. Weights and activations are rounded to 16-bit floats. Flash
  attention with 16-bit keys and values uses it too, for heads of 64 to 128 values. Mixtures of experts keep the stock
  kernels for the experts. Other cards refuse these kernels. On a PRO W7700, Llama 3.2 3B
  Q4_K_M reads a prompt of 512 tokens at 2154 tokens per second (1384 with `GGML_METAL_MUL_MM_GCN=1`) and one of 4096
  tokens at 1989 (927).
- `GGML_METAL_CHUNK=<nodes>`: how many nodes of the graph go to the card at a time, 256 without it. Fewer keep a fast card
  busier while the CPU describes the rest: Llama 3.2 3B Q4_K_M on an RTX PRO 6000 writes 326 to 328 tokens per second with 48,
  297 without. `GGML_METAL_CHUNK_GROW=<percent>` makes each chunk larger than the one before, up to 256 nodes, which was slower there.
- `GGML_METAL_NVIDIA=1`: with `GGML_METAL_SIMDGROUP_MM=1`, use `nvidia.metal`: matrix products of every quantized type with
  the matrix instruction of Nvidia's cards (weights and activations are rounded to 16-bit floats), and matrix-vector
  kernels for Q4_K, Q6_K and Q8_0. Flash attention with 16-bit keys and values uses the matrix instruction too, for heads of 64
  to 128 values, and heads of 64 or 128 have a kernel of their own for one query at a time, as when a model writes. Mixtures
  of experts keep the stock kernels for the experts. Other cards refuse the matrix instruction.
  The patch also has the Q5_0 kernels read their blocks two bytes at a time: a four-byte read there stops Nvidia's
  cards ("Misaligned Address").
  On an RTX 3060 with its clocks held high, Llama 3.2 3B Q4_K_M reads a prompt of 512 tokens at 1706 tokens per second and
  writes 113, and Llama 3.2 1B Q8_0 4460 and 171. Before these kernels, and the compiler changes that came with them, it was
  656 and 59, and 1649 and 128.
- `GGML_METAL_NVIDIA_AHEAD=<n>`: with `GGML_METAL_NVIDIA=1`, Q8_0's matrix-vector kernel asks for the weights of 2 or 4 steps
  before it waits for the first. With 4, Llama 3.2 1B Q8_0 on an RTX PRO 6000 writes 434 tokens per second instead of 414. The
  same made Q4_K and Q6_K slower there.
- `GGML_METAL_ADD_NORM=1`: a layer's sum and the RMS norm after it in one dispatch, 56 fewer per token for Llama 3.2 3B. On an
  RTX PRO 6000, with `GGML_METAL_CHUNK=44`, that model (Q4_K_M) writes 346 tokens per second instead of 329, with the same
  answers. Llama 3.2 1B Q8_0 writes 451 with `GGML_METAL_NVIDIA_AHEAD=4` as well. Not measured on other cards.

```
cd ~/llama.cpp && git apply ~/ggml-metal-device.patch && \
cp ~/mul_mm_gcn.metal ~/mul_mm_wmma.metal ~/nvidia.metal ggml/src/ggml-metal/kernels/ && \
cmake --build build -j4 --target llama-bench llama-simple
sudo ./windfall-amdgpu gfx-init --fw firmware
GGML_METAL_DEVICE_NAME="RX 460" GGML_METAL_SIMDGROUP_REDUCTION=1 GGML_METAL_NO_RESIDENCY=1 \
  ./build/bin/llama-bench -m model.gguf -ngl 99
```

`pi-round.sh` (copied to the Pi as `~/pi-round.sh`) runs the usual test
steps there; its `llama-mm` step adds the `GGML_METAL_SIMDGROUP_MM` change to
an already patched checkout and rebuilds it.

## Multi-GPU acceleration

On a stock Mac with a card in a dock ([hosts/mac](../../hosts/mac/README.md)), llama.cpp can put some of a model's layers on the card
and the rest on the Mac's own GPU. It is for models that are too large for one of them, and for long prompts:

```
GGML_METAL_DEVICE_NAME="RTX A2000,Apple M4" GGML_METAL_SIMDGROUP_REDUCTION=1 GGML_METAL_SIMDGROUP_MM=1 \
GGML_METAL_NVIDIA=1 GGML_METAL_BF16=1 GGML_METAL_NO_RESIDENCY=1 \
  ./windfall-mac run llama-bench -m MODEL -ngl 99 -ts 3/5
```

- `-ts` is each device's share of the layers, in the order of the names. `llama-bench` wants a slash between them, other programs a comma.
- The other settings on this page reach only GPUs that aren't Apple's, except `GGML_METAL_ADD_NORM`.
- Where the layers change GPU, the results go through the Mac's memory: a few kilobytes for each token written.
- Prompts longer than one batch (`-ub`, 512 tokens) keep both GPUs busy. `-ot`, `-ncmoe` and a MoE cache switch that off.
- Tokens are written by one GPU after the other, so text comes at a speed between the two. A model that fits on the faster GPU writes fastest there.
- More than 4 GiB of weights on the card need Windfall PR 379.

An RTX A2000 12GB with an M4 Mac mini (32 GB), 2026-12-30, the card's clocks held high, in tokens per second:

| Model | Layers | Prompt of 512 | Prompt of 2048 | Text |
|---|---|---:|---:|---:|
| Qwen3-Next 80B A3B UD-IQ3_XXS (33.1 GB), too large for either GPU | M4, 28 layers on its GPU and the rest on the CPU | 82 | 91 | 20.4 |
| | M4, the experts of 24 layers on the CPU | 108 | 153 | 18.7 |
| | both, `-ts 16/33` | **259** | **389** | **28.0** |
| Qwen4 35B A3B UD-Q6_K, too large for either GPU | M4, the last layer on the CPU | 260 | 274 | 22.0 |
| | both, `-ts 3/5` | 308 | **458** | **24.8** |
| Qwen4 35B A3B UD-Q4_K_M, too large for the card | M4 | **343** | 348 | 24.9 |
| | both, `-ts 3/5` | 334 | **497** | **26.0** |
| Llama 3.2 3B Q4_K_M, fits on both | M4 | 555 | 524 | 45.3 |
| | A2000 | **1228** | 1167 | **98.5** |
| | both, `-ts 3/1` | 967 | **1251** | 63.8 |

Qwen3-Next 80B leaves 1.1 GiB free on the card with that split. Its text reads well, but isn't word for word what the M4 and the CPU write.

How large a model fits on both, with a 32 GB Mac mini (macOS gives its GPU about 27 GB) and room for a context of a few thousand
tokens. Only 12 GB has been tried, with a model of 33 GB; the rest are estimates:

| Card's memory | Model's size, about |
|---:|---:|
| none | 25 GB |
| 12 GB | 36 GB |
| 16 GB | 40 GB |
| 24 GB | 48 GB |
| 32 GB | 56 GB |

Mixtures of experts suit this best, as each token uses only a small part of their weights. Qwen4's files are larger than what they
need here, because llama.cpp reads one of its tables (11 to 22 GB) from the SSD.

## Chat in a browser

`llama-server` comes with a chat page that shows each reply as it's generated, with a live tokens per second counter.
In a llama.cpp checkout with the patch and kernel above, build it (this also downloads the page) and get a model, here
Llama 3.2 3B (2 GB):

```
cd ~/llama.cpp && cmake --build build -j4 --target llama-server && \
curl -L --create-dirs -o models/Llama-3.2-3B-Instruct-Q4_K_M.gguf \
  https://huggingface.co/bartowski/Llama-3.2-3B-Instruct-GGUF/resolve/main/Llama-3.2-3B-Instruct-Q4_K_M.gguf
```

Start the server:

```
cd ~/llama.cpp && \
GGML_METAL_DEVICE_NAME="Radeon" GGML_METAL_SIMDGROUP_REDUCTION=1 GGML_METAL_SIMDGROUP_MM=1 \
GGML_METAL_NO_RESIDENCY=1 GGML_METAL_MUL_MM_GCN=1 \
  ./build/bin/llama-server -m models/Llama-3.2-3B-Instruct-Q4_K_M.gguf \
  -ngl 99 -lm none -fa on -c 8192 -np 1 --alias "Llama 3.2 3B" --host 0.0.0.0 --port 8080
```

After about 12 seconds, open `http://localhost:8080` on the same machine, or `http://<its address>:8080` on another
computer. Ctrl-C stops the server. For another model, change `-m` and `--alias`. `-c` is the context size in tokens; a
larger one uses more of the card's memory.

`--host 0.0.0.0` lets everyone on the network use the chat, without a password. Leave it out to allow only the machine
itself, or add `--api-key <key>`.

On a Pi 5 with an RX 580, replies run at about 57 tokens per second, or 25-29 with the page open in Safari on the Pi
itself. For the fastest demo, open the page on another computer.

## Finding kernels the compiler can't translate yet

`sweep.sh` compiles every ggml Metal kernel on the Mac and lists the failures
grouped by reason. It uses the Mac's own Metal to turn llama.cpp's embedded
kernel sources into AIR (no Xcode needed), then WindfallMetal's compiler on
each kernel. It runs nothing on the GPU, so it needs no reboot:

```
scp -r pectin-pi.local:llama.cpp/build/ggml/src/ggml-metal/autogenerated build/ggml-embed && \
metal/llama.cpp/sweep.sh build/ggml-embed
```
