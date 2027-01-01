# WindfallMetal

A compute-only Metal device for the AMD cards in the [README](../README.md#compatibility), on the
Raspberry Pi 5 and the Ampere Altra. Nvidia's RTX 3060 is in progress, buffers and compute only: see
[nvidia/README.md](../nvidia/README.md#metal-compute).

| Piece | Where it runs | Privileges |
| --- | --- | --- |
| `WindfallAccelerator` (kernel/windfall_accel.cpp) | kernel | owns the GFX ring and register BAR |
| `windfall-amdgpu gfx-init` (amdgpu) | Pi, once per boot | root: loads firmware through the SMU, starts the ring, hands it to the kernel |
| `WindfallMetal.bundle` (device.m) | in the app's process | any user: maps VRAM, submits indirect buffers |
| `windfall-metal-test` | Pi | any user: loads the bundle and checks it through the Metal API |

## What works

Buffers (shared and private), command queues, command buffers with completed
and scheduled handlers, and the blit encoder's `fillBuffer:range:value:` and
`copyFromBuffer:sourceOffset:toBuffer:destinationOffset:size:`, and compute:
libraries from Metal source (Apple's front end, through `_MTLDevice`),
compute pipeline states, and the compute encoder's buffers, `setBytes:`,
`dispatchThreadgroups:` and `dispatchThreads:` (partial threadgroups).

Also, tested on an RX 460 (`windfall-metal-test`, "Textures"): textures
(1D, 2D, 3D, cube and arrays, with mipmaps; views; on a buffer; from a heap)
and samplers in kernels, `replaceRegion:` and `getBytes:`, and blits between
buffers and textures. Placement heaps of private storage are one block of
VRAM, so resources in them can share memory.

Tested on an RX 580 (`windfall-metal-test`, "Linked visible
functions"): the visible functions a pipeline descriptor links
(`linkedFunctions`), inlined into the kernel. Function pointers and visible
function tables aren't supported.

Not yet: compressed and multisample textures, texture buffers, IOSurface
textures, `generateMipmapsForTexture:`, reading a cube texture without a
sampler or writing one, rendering, threadgroup buffer arguments
(`setThreadgroupMemoryLength:atIndex:`; static `threadgroup` arrays work),
samplers in argument buffers, and writing a texture from one. A kernel that needs one of these
fails at pipeline creation with an error.

Kernels that need scratch memory (more registers than there are, or a large
private array) work on RDNA4 and Nvidia cards. On GFX8 and RDNA1 to 3 that is
written but hasn't run on a card yet.

Argument buffers with buffers and values work: a kernel follows a buffer's
address from memory, reads, writes and does atomics through it, and passes it
around (tested on an RTX A4000). The app has to name such buffers with
`useResource:usage:`, as Metal demands: that is how the plug-in knows which host
copies to upload before the kernel and, with `MTLResourceUsageWrite`, to read
back after it. `useHeap:` does this for private heaps only, whose memory needs
no copies.

Kernels sample, read and measure textures from argument buffers too, and each
thread can take another one, also from an array of them. They can pick from a
constant array of `constexpr` samplers in the same way. What the argument buffer
holds is the texture's `gpuResourceID`; the app names the texture with
`useResource:usage:`. Not run on a card yet. Cube textures can only be sampled
this way, and `filter::bicubic` isn't supported with it.

Argument encoders from a list (`newArgumentEncoderWithArguments:`, which
Blender's Cycles uses) write buffers, textures and values into an argument
buffer. Samplers are left out. `test_arguments.m` compares the encoders with
those of the Mac's own GPU, and runs kernels that use what is in the buffer.
`newArgumentEncoderWithBufferIndex:` of a function isn't
supported.

Indirect command buffers work for compute if the CPU fills them. Kernels can't
fill one, and `executeCommandsInBuffer:indirectBuffer:` isn't supported.

An indirect dispatch waits for the work before it, because the CPU reads the
threadgroup counts.

Ray tracing in kernels uses the ray tracing hardware of Nvidia's RTX cards and of
RDNA4 cards (`ray_tracing.h`): acceleration structures of triangles, bounding
boxes and curves, instances, motion of primitives and instances, refits,
compaction, intersectors, and intersection function tables with functions that
the pipeline links. The CPU builds the trees in the format the card reads (`rays.h`, `rays_amd.h`), and
`compiler/air_rays_nv.cpp` puts the questions to the hardware into the kernels.
It fails with a message for intersection queries, and for motion in kernels that
ask for world space data.

The hardware knows no curves and no motion. A curve, or a triangle that moves, is
a box to it, and the kernel tests what is inside (`compiler/ray_shapes.c`; run
`compiler/ray_shapes.sh` after a change). Curves have no end caps. Kernels that say
they meet no curves have none of this code.

`test_rays.sh` checks trees and kernels without a card, and
`renderer/test/app_rays_mac.m` through Metal. `WINDFALL_RAYTRACING=0` turns ray
tracing off, and `WINDFALL_RAYS_LOG=1` prints what is built. For Blender's Cycles set `CYCLES_METALRT=1`, and MetalRT to on in
Blender's preferences. The benchmark scene of `docs/charts`:

| Card | Rays a second, a million triangles | Without | With |
|:--|---:|---:|---:|
| RTX PRO 6000 | 4.2 billion | 2.6 s | 2.0 s |
| RTX 3080 Ti | 2.7 billion | | |
| RX 9070 XT | 2.2 billion | 2.0 s | 1.6 s |

## Design notes

- **Host copies of shared buffers.** The VRAM aperture is device memory to the
  CPU: unaligned accesses and the `DC ZVA` that `memset` and `memcpy` use fault
  on it. Apps get a host copy from `-contents` instead. Before a command buffer
  uses a buffer, the copy goes to VRAM with aligned stores if its hash changed
  since the two last matched. From 32 MiB on it is looked at in pieces of 16 MiB,
  and pieces that stay the same are watched for writes instead of hashed
  (`host_changes.h`). After the GPU writes a range, that range is read
  back. Stage 5 (GART, system-memory buffers) removes the copies.
- **Shared buffers stay on the card until the app looks.** Until something calls
  a shared buffer's `-contents`, the CPU can't see its memory, so what the GPU
  writes isn't read back. The first call copies it, and from then on the buffer
  is kept in step as above. `WINDFALL_UNREAD=0` turns this off.
  `WINDFALL_STATS=1` lists what still crosses PCIe, by kind and size.
- What comes back of a shared buffer after a kernel: from where it is bound to where the kernel's stores can end for that
  grid (`paco_write_end`), which the compiler works out from the index's arithmetic. If it can't, because an index comes from
  memory or a loop, everything up to the buffer's end. `WINDFALL_WRITE_ENDS=0` always reads back all of it, and
  `WINDFALL_WRITE_ENDS=check` does too and prints `WRITE END WRONG` if something behind that end changed.
- **Managed buffers copy only what the app asks for.** With
  `MTLStorageModeManaged`, `didModifyRange:` says what goes to VRAM and
  `synchronizeResource:` what comes back, so nothing is hashed or read back
  in between. A new one that nobody has written gets its zeros from a GPU fill.
  Apps often report a whole input as changed though its bytes are the same, so
  on an Nvidia card the last change is hashed, and isn't sent again if it is
  the same and the GPU hasn't written there since (`WINDFALL_REPEATS=0`: always
  sent; `=1`: also checked on an AMD card, where Geekbench 7 got slower). On an
  Nvidia card what comes back is copied in the submission of the kernels that
  made it, if it fits into the staging memory (`WINDFALL_BACK=0`: afterwards).
  `WINDFALL_MANAGED=0` treats them as shared, for
  comparisons, and `WINDFALL_STATS=1` prints how much was read back for
  each kind when the app exits.
- On an Nvidia card a dispatch of few threadgroups goes out by SIMD-groups, so that more of the card works on it, where the
  kernel has no barrier and no threadgroup memory (`WINDFALL_SPREAD=0`: never; another number: below that many threadgroups).
- With `WINDFALL_CHAIN=1`, on a Blackwell card a dispatch that needs earlier ones is started by those, without a wait in the commands, if no more than two
  dispatches need them: 1.2 us from one small dispatch to the next instead of 1.7, before those
  dispatches flushed their atomics as they must (`late_atomics_checks` in the test program). It's off by default, because little is left of
  the gain: 1.3% more text from Llama 3.2 3B, none from Qwen3-Next, 0.3% in Geekbench 7 (2026-12-31, one run each).
- **All of VRAM, not just the aperture.** The CPU sees only the first
  256 MiB of VRAM through the BAR. Private buffers, host-backed buffers over
  32 MiB and read-only client memory (a mmap'd model file) live in the VRAM
  above it (the kernel's ALLOC with flag 1, up to 16 MiB below the top). Host
  copies of those move through an 8 MiB staging area in the aperture, one GPU
  copy per chunk. `recommendedMaxWorkingSetSize` counts both.
  `WINDFALL_HIGH=0` keeps everything in the aperture, for comparisons.
- **Pipelines compile per threadgroup size.** `paco_compile`
  (aco, linked in as `libpaco.a` with Mesa and a static
  LLVM) turns the function's AIR into gfx803 code through air2nir, NIR and
  ACO for a fixed threadgroup size. A pipeline compiles 64x1x1 when created,
  to report errors and size `maxTotalThreadsPerThreadgroup`, and any other
  size the first time it's dispatched with it.
- **Several kernels compile at once**, each on the thread that asked for its pipeline: one per CPU core, but no more than
  have 6 GB of memory each, as Blender's largest kernels take that much. Programs see the number as
  `maximumConcurrentCompilationTaskCount`; `WINDFALL_COMPILE_JOBS=n` sets it.
- **Private arrays that are indexed at run time** go to scratch memory when they are large: more than 32 words on AMD cards, 8 on
  Nvidia cards. On AMD cards, matrix kernels that mostly name their elements keep up to 128 words in registers.
  `WINDFALL_PRIVATE_WORDS=n` sets another limit, for tests. With 1,024, Blender's largest kernels need up to 24 GB to compile.
- **Compiled kernels stay on disk** for the program's next start (`aco/paco_cache.h`), if they took 50 ms or more: in
  `WindfallMetal` in the user's cache directory (`getconf DARWIN_USER_CACHE_DIR`), at most 1 GiB, and those used longest ago go
  first. Pipelines of one kernel that are made at the same time wait for the first one's code. A new build of the plug-in
  compiles everything again. `WINDFALL_KERNEL_CACHE=0` turns this off, and a path there names another directory. It is safe
  to delete.
- **RDNA4 runs waves of 32 or 64 threads**, as it suits the kernel. Metal's SIMD-groups have 32, and large kernels with many
  branches are faster with that. Small ones mostly wait for memory, and with 64 twice as many threads can wait. So a kernel is
  compiled for 32, and again for 64 if it takes at most 48 vector registers and 2 KB of code, and its threadgroups have more than
  32 threads. Kernels with matrix instructions always get 64. `WINDFALL_WAVE=32` or `64` sets it for all.
  `WINDFALL_WAVE_TRIAL=1` with `WINDFALL_PROFILE=gpu-sizes` runs each kernel both ways by chance and prints the times, and
  `WINDFALL_STATS=1` prints what each kernel is made of.
- **Private arrays on RDNA4** of more than 32 words are in scratch memory, but those of up to 128 words stay in registers if the
  kernel's loops name nearly all elements instead of calculating an index, as unrolled matrix loops do. The compiler merges
  neighboring accesses to those in scratch memory, which is cut to fit each kernel, so that one with small arrays gets more waves.
- **Counters on RDNA4 and Polaris:** threads that add to one shared counter do it once per wave instead of once per thread.
- **The cores' own counters:** `WINDFALL_COUNTERS=KERNEL:N,N,...` with `WINDFALL_PROFILE=gpu` counts what the cores do in one kernel, on RDNA4 and
  Polaris (`metal/counters_amd.h`).
- No other AMD card has run these. `WINDFALL_WAVE=32`, `WINDFALL_PASSES=3` and `WINDFALL_SCRATCH_CUT=1` turn them on for RDNA1 to 3;
  64, 0 and 0 turn them off on RDNA4. Polaris only has `WINDFALL_PASSES=3`, which makes Blender 5% faster on an RX 580.
- **Large kernels fetch their code ahead on RDNA4.** Cycles' largest kernel has far more code than a pair of cores can keep in its
  instruction cache, and nearly half of its fetches had to wait. Kernels with more than 32 KB of code now ask for the next 6 lines of
  64 bytes as they go (`mesa/patches/aco-code-prefetch.patch`). `WINDFALL_CODE_PREFETCH=n` asks for another number, 0 for none.
- **No kernel takes all registers on RDNA4.** The largest ones stop at 240 of 256 vector registers and spill the rest, so that 6 waves
  fit instead of 5 (`mesa/patches/aco-min-waves.patch`). `WINDFALL_MIN_WAVES=n` asks for another number, 0 for no limit.
- **Textures are linear on AMD cards** (tiled on Nvidia's, see `nvidia/README.md`). `aco/paco_texture.c` lays a texture out as rows of
  texels, so the copy kernel can fill and read it, and makes the descriptor the
  GPU's image instructions use. The pixel format is in the descriptor, so a
  kernel compiles once for all of them. Descriptors follow the buffers' entries
  in the binding table (`amdgpu/paco.h`). They name GB_TILE_MODE8, which must
  be amdgpu's (linear aligned): start the card with
  `gfx-init --tiling card.rec` (an RX 470 to 590 needs no recording). Linear is slower to sample than tiled.
  `aco/test/test.sh` checks layouts, descriptors and kernels without a GPU.
- **Blits are Metal kernels.** The fill and copy kernels are Pectin's own
  (`compiler/mfcs_fill_buffer.metal`, `mfcs_copy_bytes.metal`),
  compiled for gfx803 by `windfall-aco` when the bundle is built.
- **Work reaches the card early.** A command buffer's operations go into one
  submission, or into two or more when the card has nothing to do while they
  are recorded (`WINDFALL_EARLY=0` turns that off). One that only copies up
  to 64 KiB into private memory counts as completed once it is submitted:
  whatever can see the copy runs after it (`WINDFALL_QUICK=0` turns that off).
  llama.cpp waits for six of those per token. `WINDFALL_PROFILE=submits` lists
  when the card started and ended the last submissions, and how long it was
  idle before each.
- **Another name for one program.** `WINDFALL_NAME` replaces the device's name.
  Blender 4.2's Cycles skips every card without "AMD", "Intel" or "Apple" in its
  name. `WINDFALL_NAME="AMD (NVIDIA RTX A4000)"` rendered correct pictures on an
  RTX A4000, but on an Arm Mac only with one line of Cycles' kernel source changed:
  in `kernel/types.h`, line 766 packs the path state on the GPU for "Apple" only,
  while the CPU's side always packs it there. Without that, the first kernel reads
  from a wrong address. "Apple" would need no change; no render has been tried with it.
- **One process at a time.** VRAM is allocated inside the process. Two
  processes using the device would overlap. Kernel-side allocation is part of
  stage 4d.
- **Found by Metal.** The accelerator names `WindfallMetal` in
  `MetalPluginName`, so `MTLCopyAllDevices` loads
  `/Library/GPUBundles/WindfallMetal.bundle` and lists the device once
  `gfx-init` has run. It is headless and removable, so it's never the system
  default, and WindowServer gets no device. The bundle is universal (arm64,
  and an arm64e slice made as PectinMetal's), and `kernel/build.py` puts its
  CDHashes in the trust cache when `build/windfall-metal` has it, so platform
  processes may load it. Rebuild the kernel after rebuilding the bundle.
- **Model name from the PCI IDs.** The kernel sets `model` (from libdrm's
  `amdgpu.ids` for Polaris 11) and `VRAM,totalMB` on the GPU's PCI nub and the
  accelerator. System Information and the Metal device's `name` show it.

## Build and run

On the Mac, after `aco/build.sh`:

```
metal/build.sh
```

On the Pi, after `sudo ./windfall-amdgpu gfx-init --fw firmware`:

```
./windfall-metal-test
```

or, with the bundle installed in `/Library/GPUBundles` and a kernel built
after it, through Metal's own device list:

```
./windfall-metal-test --system
```
