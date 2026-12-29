# Nvidia cards (work in progress)

`windfall-nvidia` starts an Nvidia RTX 30 series card without a driver, the way `windfall-amdgpu` does for AMD cards.
The first card is the RTX 3060 12GB (GA106): on 2026-12-26 its firmware started in 1.85 s and stopped again, on an
Ampere Altra's Linux. Other GA10x cards are untested.
It can also run a compute shader (`compute`): all results were right in 3 of 3 runs on the same card and day.
The same test passes in macOS on the Altra (3 of 3 runs on 2026-12-26 and 27).

Metal compute works in macOS on the Altra (`serve`, below), textures included: on 2026-12-27 `windfall-metal-test` passed all
136 checks in 2 of 2 runs. In an earlier boot the card was started, used and stopped twice without a restart. The macOS desktop also runs on the card, through Mesa's Zink and NVK, and since the run `nvidia-apps-2` of 2026-12-27 so do apps' windows: see [the design and its results](../docs/nvidia-desktop.md).

**Blackwell (GB20x, such as the RTX PRO 6000 Blackwell):** on 2026-12-29 the firmware of an RTX PRO 6000 Blackwell Max-Q
started in 1.5 s on the Altra, in Linux and in macOS. In macOS `windfall-metal-test` passed all 164 checks in 2 of 2 runs, and llama.cpp runs on it
([benchmarks](../README.md#benchmark-results)). How it differs from the steps below is in [Blackwell](#blackwell). The macOS desktop and apps' windows run on it from boot, on DisplayPort (its only kind of output) at 3840x2160 and 60 Hz, checked through the VGA copy and the card's line counter.

These cards carry a processor (GSP) that runs Nvidia's signed firmware, which looks after clocks, power, fans and memory.
The tool does what a driver does to get that firmware going:

1. reads the VBIOS from the card's flash and takes the signed program FWSEC out of it;
2. runs FWSEC on the GSP, which protects a part of VRAM (WPR2);
3. runs `booter_load` on SEC2, which checks the GSP firmware and copies it there from host memory;
4. talks to the firmware through two message queues in host memory, until it says it is ready;
5. asks what the card is, then stops the firmware and gives the protected VRAM back.

`compute` goes on after step 4: it makes page tables in VRAM, gives the firmware the memory it wants for a graphics context,
opens a channel (a ring of commands in host memory), and sends fences and a small shader through it. The shader counts
Collatz steps for up to 65,536 numbers, from and to host memory and VRAM, and the CPU checks every result.
Then it does the same work the way Metal's apps will: `shared_test.cpp` plays the kernel and an app, and runs kernels that
went through Windfall's own Metal compiler.

### Blackwell

- The card's security processor (FSP) starts the firmware, so there is no FWSEC or booter and the VBIOS isn't needed. The tool
  sends it one message with the place of a signed program (`fmc`), which protects the VRAM and starts the GSP.
- The page tables have one more level (version 3), and the launch description (QMD 5.0), the texture headers and the order of
  8- and 16-bit texels in tiled textures are new.
- Its files go in a subdirectory of FWDIR: `nvidia/fetch_firmware.sh ~/nvidia-fw gb202`. `windfall-nvidia check - ~/nvidia-fw`
  reads them without a card.
- In macOS the kernel has 97,264 MiB of its 97,887 MiB of VRAM.
- The window into host memory must start at a multiple of 4 GiB, or the channel stops with error 69.
- The Altra's UEFI gives this card no addresses, because its VRAM window is 128 GiB. macos-on-ampere's kernel driver sets them.
- After a minute without work the card's memory is slow at first: 43 GB/s in the first test of `windfall-metal-test --perf`, about
  1,700 GB/s from the next one on. `--clocks max` avoids that. llama.cpp is as fast without it.
- The built-in shaders for it (`shaders/*_blackwell.hpp`) were made with Mesa 26.3.3.
- The protected VRAM is given back after a stop, and the card then starts again. After a run that didn't stop cleanly, a reset by
  Linux (FLR) was enough; the card's own firmware needs some seconds after it. One [owner of this card](https://forums.developer.nvidia.com/t/rtx-pro-6000-blackwell-max-q-10de-2bb4-flr-fails-on-vfio-pci-release-after-kvm-guest-shutdown-gpu-inaccessible-until-cold-power-cycle/386790) needed a power cycle after a VM.

| File | |
|---|---|
| `gsp.cpp`, `gsp.hpp` | The steps above, for any host: registers and memory come through `Bus` |
| `gsp_abi.hpp` | What firmware 570.144 expects in memory |
| `compute.cpp`, `compute.hpp` | Page tables, a channel and compute shaders |
| `shared_test.cpp`, `shared_test.hpp` | Metal kernels, launched as the kernel and the Metal plug-in do it |
| `../include/windfall_nvidia.h` | The card's commands, and what the tool hands to the kernel |
| `../amdgpu/paco_nvidia.h` | How a Metal kernel is launched: a grid may take several launches |
| `display.cpp`, `display.hpp` | Monitors and a picture on the card's own outputs |
| `screen.cpp`, `screen.hpp` | The macOS desktop on them |
| `mirror.cpp`, `mirror.hpp` | The same for a host that draws it itself, into RAM (the Pi 5): the card's copy engine fetches each picture |
| `sensors.cpp`, `sensors.hpp` | Power, temperature and clocks, and the file that `monitor` reads |
| `rm_abi.hpp` | The firmware's calls for all of that |
| `nvdec.hpp`, `nvenc.hpp`, `nvenc_controls.hpp`, `video_abi.hpp` | What the video decoder and encoder are told |
| `video.cpp`, `video.hpp` | Those engines at work: channels and sessions |
| `video_service.cpp`, `video_service.hpp` | Shares them between programs, see [Video](#video) |
| `video_test.cpp`, `video_test.hpp` | `video-test` |
| `shaders/` | The test shader, compiled with Mesa's NAK. `generate.sh` makes `collatz.hpp`, `generate-metal.sh` the Metal kernels' and their texture; the build doesn't need Mesa |
| `windfall_nvidia.cpp` | The command line tool, with its Linux backend |
| `kext_bus.hpp` | Its macOS backend, through the kernel's `WindfallAccelerator` |
| `gsp_sim.cpp`, `display_sim.inc` | The simulated card, `ci/nvidia_sim.sh` runs it |
| `test-linux.sh` | The test on a real card |

### Video

GA10x cards have one decoder and one encoder of an older kind (classes C7B0 and C7B7). On an RTX A2000 12GB in the Raspberry Pi 5
(2026-12-29, 806167d) eight H.264 and HEVC streams, one of them with 10 bits and two in 4K, decode exactly like ffmpeg with `video-test`,
and encoding works in both up to 4K. The H.264 encoder stops at a reference picture that isn't whole blocks wide, so its size is
rounded up. ffmpeg through VideoToolbox, the charts' 4K clips:

| 4K, RTX A2000, Pi 5 | Frames per second | On the card, for each frame |
|---|---|---|
| Decode H.264 | 38.7 | 20.7 ms |
| Decode HEVC | 42.8 | 17.9 ms |
| Encode H.264 | 35.1 (47.6 dB) | 20.8 ms |
| Encode HEVC | 35.5 (48.3 dB) | 21.0 ms |

Decoding includes the copy over the Pi's one PCIe lane, 15 ms for a 4K picture. The Pi's CPU decodes 4K faster (66.0 and 48.8).

On an RTX PRO 6000 Blackwell Max-Q (2026-12-29, `video-test`) all four decoders (NVDEC) and three encoders (NVENC) work:
H.264 and HEVC decode exactly like ffmpeg, HEVC also with 10 bits, and encoding works in both up to 4K. For 10 bits the engine needs a bit that no
header names (`reserved7` in `nvdec.hpp`), found by trying on the card. ffmpeg through VideoToolbox, one 4K stream of the charts' clips
(`docs/charts/video-bench.sh`, 0afa55f), in macOS on the Ampere Altra with the card drawing the desktop:

| 4K | Frames per second | On the card, for each frame |
|---|---|---|
| Decode H.264 | 125.3 | 4.85 ms |
| Decode HEVC | 170.4 | 2.45 ms |
| Encode H.264 | 86.4 (47.7 dB) | 10.04 ms |
| Encode HEVC | 93.2 (48.2 dB) | 9.14 ms |

Another 4K clip, HEVC with 10 bits, decodes at 115 fps, or 94 with ffmpeg's copy back to the CPU. ffmpeg waits for each decoded picture, so several
CPU cores unpack and copy it; for encoding, the service prepares the next picture while the card has the current one.

HandBrakeCLI encodes with both codecs too, and OBS records with `org.windfall.video.h264`.

While video keeps the engines busy for more than a third of the time, `serve` asks for the card's fastest state, whatever `--clocks` says:
the firmware left it slow when nothing else ran, and decoding was about half as fast. Playing a film or recording in real time mostly needs less than that.

`serve` offers them to VideoToolbox through the same plug-in as on AMD cards (`windfall video`, see
[the package](../package/README.md#video-encoding-and-decoding)): H.264 and HEVC, which it also decodes with 10 bits. Pictures go
through shared memory; the service turns them into the engines' tiles and back. A channel that fails takes only its engine away.

`video-test FWDIR [--logs DIR] [STREAM.h264|STREAM.hevc ...]` needs no macOS around it. It decodes the streams, each to `STREAM.yuv`
(compare that with `ffmpeg -i STREAM -pix_fmt nv12 -f rawvideo -`, or `p010le` for 10 bits), then encodes pictures of its own, decodes them again and compares.
`encode:HEVC,WIDTH,HEIGHT,PRESET,BITRATE,PICTURES` in place of a stream, with 0 or 1 for `HEVC`, runs one such encoder test alone.

## Test on a card

On the machine's Linux, with the card in. Nothing is written to the card's flash.

```sh
nvidia/fetch_firmware.sh ~/nvidia-fw
sudo nvidia/test-linux.sh record ~/nvidia-out
sudo nvidia/test-linux.sh start ~/nvidia-out ~/nvidia-fw     # ends with PASS or FAIL
sudo nvidia/test-linux.sh compute ~/nvidia-out ~/nvidia-fw   # the same with the shader
sudo nvidia/test-linux.sh restore ~/nvidia-out
```

`start` and `compute` work with physical addresses, so they switch the card's IOMMU group to `identity` while they run. A card can
write to any memory then. The tool stops the firmware and turns the card's DMA off before it gives its memory back, also after an
error or Ctrl-C. If it is killed, its memory stays reserved until the card has been reset.

### macOS

On the Altra, macos-on-ampere's kernel part gives `WindfallAccelerator` the card. The tool needs a payload made for this card,
because the register window of an Nvidia card is larger (16 MiB). Its kernel part accepts one since [PR 176](https://github.com/geerlingguy/macos-on-ampere/pull/176). Build it on Linux and run it on macOS as root:

```sh
ZIG=path/to/zig nvidia/build.sh malum windfall-nvidia.mac
sudo ./windfall-nvidia.mac identify
sudo ./windfall-nvidia.mac compute FWDIR
```

It takes its memory from the kernel's host window, which nothing else uses while this card is in. macOS can't reset the card
yet: if a run ends with "NOT stopped cleanly" or is killed, restart the machine before the next one.

On the Raspberry Pi 5 the [package](../package/README.md#nvidia-cards) has the tool (`nvidia/build.sh pi5`). The Pi's PCIe doesn't
see the CPU's caches, so there the tool writes them back before the card reads its memory and drops them before it reads the
card's answers (`Bus::sync`). Its host window is made of pieces of 4 to 128 MiB,
because RAM in one large piece isn't always there. `ioreg -rk WindfallState` shows what became of the card, without root. The
simulator runs both cases. An RTX A2000 12GB starts in 2 to 4 s there (2026-12-28).

On a stock Mac with the card in a dock, [hosts/mac](../hosts/mac/README.md)'s driver extension stands in for the kernel part
(`nvidia/build.sh mac`). `compute` and `serve` passed on the RTX 3060 in an M4 Mac mini's USB4 dock on 2026-12-28, and the card started
again after each stop.

### Metal compute

```sh
sudo ./windfall-nvidia.mac serve FWDIR
```

`serve` starts the card, gives the kernel its channel and stays until Ctrl-C or SIGTERM. Apps then find the card as a Metal
device through `WindfallMetal.bundle` ([metal/README.md](../metal/README.md)). When `serve` ends, apps' work on the card fails
and macOS must be restarted before the card is used again if it did not stop cleanly.

`--clocks max` asks the firmware for the card's fastest state while `serve` runs, which costs power. The default, `auto`, leaves the
state to the firmware. Both print the state at the start and at the end. With `auto` the
RTX 3060 goes to its fastest state (P0) by itself under load. The benchmarks were run with `max`.

- The kernel puts each app's commands in the card's ring with a fence behind them, as it does for AMD's cards.
- Kernels are compiled by Mesa's NAK. `aco/build.sh` and `metal/build-zig.sh` include it when `rustc` (1.85 or later, with the
  `aarch64-apple-darwin` target for macOS), `bindgen` (0.71.1 or later) and `cbindgen` are there. Without them the plug-in leaves Nvidia cards alone.
- Textures have the card's own tiled layout (blocks of 512-byte pieces, `aco/paco_texture.h`), as Mesa's NIL lays them out. Only
  a 2D texture on a buffer has rows. The card wants tiled memory mapped as a kind of its own, so `serve` maps VRAM a second time
  for them (`WF_NV_TILED`). Shaders name textures and samplers by their places in two tables in VRAM. Each app has its own and
  sets them in every submission. Blits use a kernel that knows the layout (`copy_plane`).
  The plug-in needs a `windfall-nvidia` that is as new as itself.
- Each program has a channel of its own while there are free ones, so a kernel that stops the card takes only its program off it.
- The card stops at a load that isn't aligned to its size. Neighboring bytes and halves are read as whole words, and vectors in
  buffers element by element, because llama.cpp and Apple's MPS don't keep to Metal's alignment (`aco/test/loads.sh`). If a
  vector's address depends on strides from the arguments, the kernel has both ways and picks one when it starts.
- Loads take hundreds of cycles, so they start early: loads behind a condition carry it themselves, and small loops around
  loads run four rounds at once. `metal/test_loads.m` compares such kernels with the CPU.
- `WINDFALL_NV_CHECK=1` finds kernels that write over the launches, and lists what ran when the card stopped.
- Registers that don't fit and private arrays of more than 8 words are in scratch memory, 4 KiB per thread at most. Each process
  has its own area for as many threads as the largest GA10x or GB20x card runs. Smaller arrays are branches over registers. With 32 words,
  a stack for walking a tree, those took 1.5 times as long as scratch memory.
- Not done: GPU timestamps (`WINDFALL_PROFILE=gpu`), the card's copy engines.

### Power, temperature and clocks

```sh
./windfall-nvidia.mac monitor --seconds 60    # while serve runs; no root needed. Without --seconds: until Ctrl-C
```

`monitor` prints a line per second: the card's power now, its average and its limit, the temperatures, the clocks, the performance state,
how busy the shaders are in percent, and what keeps the clocks down (`power`: the limit; `idle`; `heat`). At the end come the average and the highest
power. This is the card's own measurement, so it is less than what a meter at the wall shows for the whole computer.

The firmware measures twice a second and writes the readings into a page of host memory by itself (`NV00DE_SHARED_DATA` in Nvidia's open
kernel modules). `serve` copies them into `/tmp/windfall-nvidia.sensors`. `compute` prints one line of them, too. A `-` stands for what a card
or its firmware doesn't tell. The clocks are those the firmware has set, not measured ones. The fan's speed is not among the readings.

Run on an RTX PRO 6000 Blackwell Max-Q in macOS on 2026-12-29: 20 W idle, 241 to 248 W while Llama 3.2 3B writes and up to 293 W while it reads
prompts, with a limit of 300 W. That card doesn't tell its memory's temperature. llama.cpp was 0.5 to 0.7% slower than in an earlier run without
the readings; whether they are the cause isn't known. Not yet tried on an RTX 30 card.

### Monitors on the card's own outputs

```sh
sudo ./windfall-nvidia.mac outputs FWDIR              # which connectors there are, and the monitors' names and modes
sudo ./windfall-nvidia.mac picture FWDIR --hold 30    # a test picture on HDMI for 30 seconds
```

Run on the RTX 3060 in macOS on 2026-12-27, with a JetKVM on HDMI: color bars, gray ramp and white frame at 1920x1080, 60 Hz, set in 87 ms. The firmware finds the monitors, reads their EDIDs and runs clocks and
links. The picture goes through two channels of the display engine (core and window), whose commands and names for memory are in
VRAM. `picture` uses the monitor's preferred mode up to a pixel clock of 340 MHz (1920x1080 at 60 Hz if there is no EDID).
Then it checks that the line being sent changes.

With `serve FWDIR --monitor hdmi` the macOS desktop is on that monitor too (`screen.cpp`):

- `serve` sets three buffers of 32 MiB in VRAM aside and prints where. The renderer (`MALUM_GPU_SCANOUT`,
  `MALUM_GPU_SCANOUT_STEP`) copies each frame into one of them, GPU to GPU. NVK can't import memory, so
  `radeonsi/nvkmd_windfall.c` puts an ordinary linear image there.
- The kernel tells `serve` which buffer WindowServer swapped in last, and where the pointer is (`WF_SEL_SCREEN`, about once a
  millisecond). `serve` shows that buffer from the next frame on. The pointer is the display engine's own.
- On the Pi 5 the kernel only knows which IOSurface was swapped in last. There the renderer writes into a small shared file whose
  frame is in which buffer (`include/windfall_desktop.h`). While no renderer runs, the card copies the Pi's own picture (`mirror.cpp`).
- macOS offers the monitor's modes in System Settings and picks one. A picture smaller than the mode fills the screen.
- Without a monitor there, or if the display engine refuses something, `serve` says why and goes on without it.

Run on the RTX 3060 in macOS from boot on 2026-12-27, with a JetKVM on HDMI: the desktop, the pointer and changes between
1920x1080 at 60 Hz, 1280x720 at 120 Hz and 1280x720 enlarged to 1080p were right, with no refused draw and a clean stop after 2,287 frames.
Dragging a window runs at 57 frames a second at 1080p60 (17.4 ms each; 33.5 ms before the card wrote the VGA screen's picture itself).
In a drag of 300 frames, 5 to 8 took over 25 ms and the longest 100 ms. The mode
changes were made with a command-line tool, not in System Settings.

On a stock Mac, `windfall-mac start --monitor any` and `windfall-mac desktop` make that monitor a second display (`desktop.cpp`, `mac_screen.hpp`).
The Mac's own GPU draws it and the card's copy engine fetches the frames, 57 a second for full-screen movement at 1280x720 on 2026-12-28.

DisplayPort ran on the RTX 3060 in macOS from boot on 2026-12-28, with an LG Ultra HD: `serve` trained four lanes at 5.4 Gbit/s and set 1920x1080,
then 3840x2160, both at 60 Hz. UEFI's own picture on that port must go off first, in an update of its own: without that, the display engine
got stuck. The picture was right, and still there after the monitor had been off for 10 seconds; that monitor kept its link meanwhile.
With the cable pulled and put back, `serve` noticed the lost link and set it up again. HDMI works with
the same change (1920x1080 at 60 Hz, run `nvidia-hdmi-1228-113604`), also while UEFI's picture is on a DisplayPort monitor beside it.
That monitor is then told to sleep and its link goes off: before, an LG flashed "no input" every 15 to 30 seconds. With this it stays dark.
Slower links and repeaters have only run in the simulator. `--monitor dp` puts the desktop there, and `--monitor any` on the
first connector with a monitor (`picture` also takes these). The EDID and what the monitor can do are read over the AUX channel. The
firmware trains the link: up to four lanes of 5.4 Gbit/s, enough for 4K at 60 Hz, and less if the cable doesn't carry that. When
the firmware reports a change on the port, and otherwise every 32 seconds, `serve` looks whether the monitor still has its link, and
sets it up again after the monitor was off.

Without a monitor, or when it is pulled out, `serve` looks for the next one, on every port that `--monitor` allows, and gives macOS its
name, modes and sound. On December 29, 2026, an RTX A2000 in a Pi 5 went from a monitor on one Mini DisplayPort connector to
another in about 2 seconds, and then to an HDMI device behind a passive adapter, without a restart.

Not done: HDMI above 340 MHz (4K at 60 Hz needs scrambling), several monitors on one DisplayPort connector or at once.

Sound ran on an RTX A2000 in a Pi 5 on December 28, 2026: macOS lists the monitor and the codec plays. On December 29 it was heard, clean, over DisplayPort and over HDMI through a passive adapter. Once a picture is on, `serve` tells the card's HD Audio codec what the monitor
plays, through the firmware and in nouveau's order. The samples come from `windfall-amdgpu audio`, on the Pi 5 only: the codec takes
the HD Audio specification's own verbs, and the program sends the infoframe for sound.
