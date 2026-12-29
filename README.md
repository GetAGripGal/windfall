# Windfall

[![CI](https://github.com/geerlingguy/windfall/actions/workflows/ci.yml/badge.svg)](https://github.com/geerlingguy/windfall/actions/workflows/ci.yml)

A modern Metal AMD/Nvidia driver for macOS on Arm.

<p align="center">
  <img src="docs/images/amd-gpu-raspberry-pi.jpg" alt="A Raspberry Pi 5 next to a Sapphire AMD Radeon graphics card" width="600">
</p>

## Compatibility

| | RX 460 | RX 580 | RX 6700 XT | PRO W7700 | RX 9070 XT | RTX 3060 | RTX PRO 6000 Blackwell |
|---|:---:|:---:|:---:|:---:|:---:|:---:|:---:|
| Raspberry Pi 5 | ✅ | ✅ | ✅ | ✅ | ✅ | Untested | Untested |
| Ampere Altra | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ |
| M4 Mac mini | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | Untested |

Other cards may work but are not yet verified.

| Card | Chip | PCI ID (1002:) | Expected |
|---|---|---|---|
| RX 470, 480, 570, 590 | Polaris 10, 20, 30 | 67df | Should work |
| RX 560 | Polaris 21 | 67ef, 67ff | Should work |
| RX 540, 550 | Polaris 12 | 6980-699f | Might work |
| RX 6700, 6750 XT | Navi 22 | 73df | Should work |
| RX 6600, 6650 XT | Navi 23 | 73ff, 73ef | Needs driver changes |
| RX 6800, 6900 XT, 6950 XT | Navi 21 | 73bf, 73af, 73a5 | Needs driver changes |
| RX 6400, 6500 XT | Navi 24 | 743f | Needs driver changes |
| RX 7700 XT, 7800 XT | Navi 32 | 747e | Needs driver changes |
| RX 9070 | Navi 48 | 7550 | Should work |

## Supported features

| | RX 460 | RX 580 | RX 6700 XT | PRO W7700 | RX 9070 XT | RTX 3060 | RTX PRO 6000 Blackwell |
|---|:---:|:---:|:---:|:---:|:---:|:---:|:---:|
| **Displays** | | | | | | | |
| HDMI | ✅ | ✅ | ✅ | ✅ <sup>1</sup> | ✅ | ✅ | N/A |
| DisplayPort | Untested | Untested | ✅ | ✅ | ✅ | ✅ | ✅ |
| DVI | Untested | Untested | N/A | N/A | N/A | N/A | N/A |
| Changing resolution in macOS | ➖ | ➖ | ✅ | ✅ | ✅ | ✅ | ✅ |
| Same picture on several monitors <sup>2</sup> | Untested | ✅ | ➖ | ➖ | ➖ | ➖ | ➖ |
| Sound over HDMI and DisplayPort <sup>7</sup> | ➖ | ➖ | Untested | ✅ | ✅ | Untested | ✅ |
| **Graphics and compute** | | | | | | | |
| Desktop drawn by the card | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ |
| Metal compute | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ |
| Metal textures | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ |
| Metal graphics in apps <sup>3</sup> | Untested | Untested | ✅ | ✅ | ✅ | ✅ | ✅ |
| Metal ray tracing in apps <sup>4</sup> | Untested | Untested | Untested | Untested | ✅ | ✅ <sup>6</sup> | Untested |
| Metal mesh shaders in apps | N/A | N/A | Untested | ✅ | Untested | ✅ <sup>6</sup> | Untested |
| **Video** | | | | | | | |
| Hardware video encoder <sup>5</sup> | ➖ | ➖ | ➖ | ✅ | ✅ | ✅ <sup>6</sup> | ✅ |
| Hardware video decoder <sup>5</sup> | ➖ | ➖ | ➖ | ✅ | ✅ | ✅ <sup>6</sup> | ✅ |
| **Power** | | | | | | | |
| Clock, power and fan control | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ |

✅ works, ➖ not working yet, N/A not on this card.

<sup>1</sup> The PRO W7700 has only DisplayPort connectors. An HDMI monitor needs a passive adapter.<br>
<sup>2</sup> On the Raspberry Pi 5.<br>
<sup>3</sup> On the Ampere Altra. On the Raspberry Pi 5, the Pi's own GPU draws apps' Metal graphics, except in apps named with [`windfall apps`](package/README.md#apps-drawn-by-the-card) (tested with Maps on the PRO W7700).<br>
<sup>4</sup> Intersectors and ray queries over triangles, bounding boxes and instances. The shader follows the ray itself, so it needs no ray tracing hardware and uses none. Not supported: motion and curves, and any ray tracing on Windfall's compute-only Metal device.<br>
<sup>5</sup> H.264 and HEVC, in programs started with [`windfall video`](package/README.md#video-encoding-and-decoding). The PRO W7700 on the Raspberry Pi 5, the RX 9070 XT and the RTX PRO 6000 on the Ampere Altra. The encoder is VCE on Polaris, VCN on newer AMD cards and NVENC on Nvidia. The decoder is UVD on Polaris, VCN on newer AMD cards and NVDEC on Nvidia.<br>
<sup>6</sup> On an RTX A2000 12GB, which has the same chip, in the Raspberry Pi 5. Ray tracing and mesh shaders with Windfall's own tests, video with ffmpeg.<br>
<sup>7</sup> On the Raspberry Pi 5. The RTX PRO 6000 on the Ampere Altra, over DisplayPort.

## Benchmark results

The [benchmark charts](https://windfall.jeffgeerling.com/) compare all cards and computers, with each computer's built-in CPU or GPU as the baseline. To add a result, see [their README](docs/charts/README.md#add-or-update-a-result).

| Benchmark | Pi 5, RX 580 8 GB | Pi 5, RX 6700 XT 12 GB | Pi 5, PRO W7700 16 GB | Pi 5, RX 9070 XT 16 GB | Pi 5, RTX A2000 12 GB | Ampere Altra, RX 580 8 GB | Ampere Altra, RX 6700 XT 12 GB | Ampere Altra, PRO W7700 16 GB | Ampere Altra, RX 9070 XT 16 GB | Ampere Altra, RTX 3060 12 GB | Ampere Altra, RTX PRO 6000 Blackwell Max-Q 96 GB |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Geekbench 7 Metal GPU | [25463](https://browser.geekbench.com/v7/gpu/536374) | [94220](https://browser.geekbench.com/v7/gpu/554843) | [93373](https://browser.geekbench.com/v7/gpu/540574) | [134044](https://browser.geekbench.com/v7/gpu/554714) | [61830](https://browser.geekbench.com/v7/gpu/555409) | [4682](https://browser.geekbench.com/v7/gpu/533753) <sup>1</sup> | [119074](https://browser.geekbench.com/v7/gpu/536071) | [117190](https://browser.geekbench.com/v7/gpu/537853) | [161493](https://browser.geekbench.com/v7/gpu/554977) | [79398](https://browser.geekbench.com/v7/gpu/554743) | [262208](https://browser.geekbench.com/v7/gpu/555798) |
| Llama 3.2 3B prompt processing (tokens/s) | 417.7 | 1132.4 | 2152.1 <sup>2</sup> | 2436.8 | 1185.3 | 423.9 | 1179.5 | 1382.9 | 2598.0 | 1784 | 8081.6 |
| Llama 3.2 3B token generation (tokens/s) | 59.0 | 110.6 | 124.0 <sup>2</sup> | 159.2 | 89.1 | 62.7 | 123.8 | 128.9 | 190.4 | 114.8 | 345.8 |
| vkQuake at 1920x1080, full screen (fps) | Untested | Untested | Untested | Untested | 68 <sup>4</sup> | Untested | Untested | Untested | Untested | Untested | 119 |
| Godot's third-person shooter demo, 1280x720 window (fps) | Untested | Untested | Untested | Untested | 9 <sup>3</sup> | Untested | Untested | Untested | Untested | Untested | 16 |
| Desktop frames while a window moves (capped at 60 fps) | About 60 | About 60 | About 60 | Untested | About 47 | 57-58 | 57-59 | 56-59 | 57-58 | 57 | 57-59 |

<sup>1</sup> Probably far too low: this run is from before Windfall stopped copying buffers needlessly ([#48](https://github.com/geerlingguy/windfall/pull/48), [#56](https://github.com/geerlingguy/windfall/pull/56)), and the card needs a rerun. With both changes and faster waits, the RX 6700 XT went from 6438 to 119074.<br>
<sup>2</sup> With newer Windfall and its kernel for RDNA3's matrix instructions. The same card's run on the Ampere Altra is older.<br>
<sup>3</sup> With MetalFX, the demo's default, and the desktop drawn by the card; 11 with FSR 2. The Pi's CPU is the limit.<br>
<sup>4</sup> With the desktop drawn by the card; 24.8 with the desktop drawn by the Pi's GPU, which gets each picture through the CPU. The middle of twelve runs; six runs earlier the same day reached 72.

- **Llama:** `llama-bench` with Llama 3.2 3B Instruct Q4_K_M, a 512-token prompt and 128 generated tokens, all layers on the card, with [Windfall's patch and GCN prompt kernel](metal/llama.cpp) (`GGML_METAL_MUL_MM_GCN=2` on the RX 6700 XT, `GGML_METAL_MUL_MM_GCN=1` on the RX 9070 XT in the Pi 5, `GGML_METAL_MUL_MM_WMMA=1` on the PRO W7700 in the Pi 5 and the M4 Mac mini, `GGML_METAL_NVIDIA=1` on the RTX A2000 and RTX 3060, and with `GGML_METAL_MUL_MM_GCN=1`, `GGML_METAL_CHUNK=44` and `GGML_METAL_ADD_NORM=1` on the RTX PRO 6000).
- **High clocks:** the RX 6700 XT, the PRO W7700 and the RX 9070 XT idle in a low-power mode, in which short work is slower. Their Geekbench runs had the memory clock held high. For benchmarks, do the same with `sudo windfall-amdgpu clocks --mclk-level max`, which lasts until the next restart. Llama runs as fast without it, except on the RX 460, whose prompts are 25% faster with it. The RTX A2000, the RTX 3060 and the RTX PRO 6000's Geekbench ran with [`--clocks max`](nvidia/README.md).
- **Desktop frames:** frames the card drew during a scripted window move. Each host used its own script. The Pi's own HDMI port shows about 28 of those frames a second.
- **More results:** the Altra's runs, settings and logs are in macos-on-ampere's [BENCHMARKS.md](https://github.com/geerlingguy/macos-on-ampere/blob/master/docs/BENCHMARKS.md).

### Video

4K H.264 and HEVC with ffmpeg, in frames per second, measured with [`video-bench.sh`](docs/charts/video-bench.sh) on 2026-12-29. The CPUs use x264 and x265 with the `medium` preset.

| | RTX PRO 6000 Max-Q, Ampere Altra | RTX A2000, Raspberry Pi 5 | Ampere Altra's CPU, 128 cores | M4 Mac mini's VideoToolbox | Raspberry Pi 5's HEVC decoder | Raspberry Pi 5's CPU |
|---|---:|---:|---:|---:|---:|---:|
| Encode H.264 | 86.4 | 35.1 | 69.1 | 60.5 | | 7.3 |
| Encode HEVC | 93.2 | 35.5 | 19.5 | 57.9 | | 3.5 |
| Decode H.264 | 125.3 | 38.7 | 390.1 | 150.3 | | 66.0 |
| Decode HEVC | 170.4 | 42.8 | 178.9 | 157.2 | 115.3 | 48.8 |

### Apple silicon Macs

macOS has no AMD or Nvidia driver on Apple silicon. With the card in a Thunderbolt or USB4 dock, Windfall's [driver extension](hosts/mac) gives a Mac Metal compute on it. Tested on an M4 Mac mini with an RX 460, an RX 580, an RX 6700 XT, a PRO W7700, an RX 9070 XT and an RTX 3060.

| | RX 460 | RX 580 | RX 6700 XT | PRO W7700 | RX 9070 XT | RTX 3060 |
|---|:---:|:---:|:---:|:---:|:---:|:---:|
| Metal compute in Windfall's own tests | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ |
| llama.cpp, started with `windfall-mac run` | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ |
| Connecting the dock while macOS runs | ✅ | ✅ | ✅ | ✅ | ✅ | Untested |
| Geekbench 7, started with `windfall-mac run` | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ |
| A second Mac display on the card's own port, drawn by the Mac's GPU | ➖ | ➖ | ➖ | ✅ | ✅ | ✅ |
| 3D in one program, started with `windfall-mac draw` | ➖ | ➖ | Godot | vkQuake and Godot | vkQuake and Godot | vkQuake and Godot |
| Sleep | Untested | Untested | Untested | Untested | Untested | Untested |
| Desktop and apps drawn by the card | ❌ | ❌ | ❌ | ❌ | ❌ | ❌ |
| The card in every app's list of GPUs | ❌ | ❌ | ❌ | ❌ | ❌ | ❌ |
| System Integrity Protection on | ➖ | ➖ | ➖ | ➖ | ➖ | ➖ |

✅ works, ➖ not working yet, ❌ not possible on stock macOS, as far as we know.

| Benchmark on the M4 Mac mini | RX 460 4 GB | RX 580 | RX 6700 XT | PRO W7700 | RX 9070 XT | RTX 3060 12 GB | M4's own GPU (10 cores) |
|---|---:|---:|---:|---:|---:|---:|---:|
| Geekbench 7 Metal GPU | [23329](https://browser.geekbench.com/v7/gpu/554783) | [45841](https://browser.geekbench.com/v7/gpu/554503) <sup>1</sup> | [137433](https://browser.geekbench.com/v7/gpu/554414) | [157198](https://browser.geekbench.com/v7/gpu/554371) | [225756](https://browser.geekbench.com/v7/gpu/548261) | [88869](https://browser.geekbench.com/v7/gpu/554923) | [55821](https://browser.geekbench.com/v7/gpu/548253) |
| Llama 3.2 3B prompt processing (tokens/s) | 202.4 | 424.1 | 1180 | 2268 | 2584.1 | 1800 | 555.1 |
| Llama 3.2 3B token generation (tokens/s) | 30.9 | 64.1 | 127.7 | 147.6 | 199.4 | 117.2 | 45.9 |
| vkQuake at 1920x1080, full screen (fps) | ➖ | ➖ | Untested | Untested | 95 | 170 <sup>2</sup> | 211 |
| Godot's third-person shooter demo, 1280x720 window (fps) | ➖ | ➖ | 69 | 66 | 79 | 105 | 100 |

<sup>1</sup> With the memory clock on automatic; the other cards' was held high.

<sup>2</sup> In a window, where each frame goes from the card back to the Mac.

## Nvidia GPU Support

In progress. On the Ampere Altra, in Linux and in macOS, Windfall's own code starts an RTX 3060 12GB and runs compute shaders on it, and in macOS apps can use it for Metal compute. The card can also draw the macOS desktop, shown over the Altra's VGA: macos-on-ampere's `harness/astra-nvidia` starts it from boot (3 of 3 boots on 2026-12-27).

App windows are drawn by the card as well: 12 of 12 apps were right on 2026-12-27. The desktop also shows on the card's own HDMI port, up to 1920x1080 at 60 Hz so far.

llama.cpp runs on it as well ([benchmarks](#benchmark-results)). DisplayPort works too, tested with one monitor at 4K and 60 Hz. What is left is in macos-on-ampere's [ROADMAP](https://github.com/geerlingguy/macos-on-ampere/blob/master/ROADMAP.md). On an M4 Mac mini with the card in a USB4 dock, [Metal compute works](#apple-silicon-macs). An RTX PRO 6000 Blackwell Max-Q (96 GB) runs Metal compute and llama.cpp on the Ampere Altra since 2026-12-29, with [all of its memory](nvidia/README.md#blackwell). It also draws the macOS desktop and apps' windows from boot, on DisplayPort at 4K and 60 Hz, and macOS's sound plays on that monitor.

On the Raspberry Pi 5, an RTX A2000 12GB runs Metal compute, apps' 3D graphics, ray tracing and mesh shaders, and draws the desktop, on its own DisplayPort at up to 1920x1080 and 60 Hz (2026-12-29), started by [the package](package/README.md#nvidia-cards). Sound plays there without errors, but nobody has listened to it yet. Games there, with the CPU as the limit in most:

| Frames per second on the RTX A2000 in the Raspberry Pi 5 | Desktop drawn by the Pi's GPU | Desktop drawn by the card |
|---|---:|---:|
| SuperTuxKart, 1280x720 window (its limit is 120) | 115 | 115 |
| vkQuake, 1920x1080 full screen | 24.8 | 68 |
| UZDoom, 1536x864 window (13 if the Pi's GPU also draws the game) | 26 | 61 |
| Godot, a small scene with Vulkan | 31-36 | 58-66 |
| 0 A.D. | 27 | 57 |
| Godot's third-person shooter demo, 1280x720 window, with MetalFX, its default | 8 | 9 |
| The same with FSR 2 | 10 | 11 |

The RTX 3060 hasn't been tried there yet, and other Nvidia cards haven't been tried at all.

See the [Nvidia README](nvidia/README.md) for more details.

## Install

### Raspberry Pi 5 (Pectin or Malum)

You need:

- A Polaris card, an RX 6700 XT, a PRO W7700 or an RX 9070 XT
- macOS 27.2.1 (26B131) on a Pectin or Malum main branch from Dec 22, 2026 or later
- For the desktop, a monitor or HDMI dummy plug in the Pi's own HDMI port. With Pectin's main branch from Dec 24, 2026 or later the port can stay empty, and the desktop takes the resolution of the monitor on the card ([details](amdgpu/README.md#mirroring-the-pis-desktop))

Build the package on an Apple silicon Mac (Command Line Tools, and `brew install llvm lld meson ninja`; for an Nvidia card also `rust bindgen cbindgen`):

```sh
package/build.sh        # build/windfall-pi5.tar.gz
scp build/windfall-pi5.tar.gz PI:
```

On the Pi, with internet for the card's firmware:

```sh
tar xf windfall-pi5.tar.gz
sudo windfall-pi5/windfall install    # if an RX 580 drops out under load: add --gfx-init "--power-limit 110 --sclk-max 1100"
sudo reboot
```

Metal compute apps can now use the card. Check it with `/usr/local/windfall/windfall-metal-test --system`.

| To | Run |
|:---|:---|
| See what is installed | `sudo windfall status` |
| Update Windfall | `install` from the new package, then restart |
| Put it back after a Pectin or Malum update | `sudo windfall install`, then restart |
| Show the desktop on the card's HDMI port | `sudo windfall mirror on` |
| Let the card draw the desktop (needs a [recording](#card-recording); keep the mirror on) | `sudo windfall desktop card.rec pipelines.bin`, then restart |
| The same on an RX 6700 XT, PRO W7700 or RX 9070 XT, which need no recording | `sudo windfall desktop on`, then restart |
| Let the card draw an app, such as Maps | `sudo windfall apps Maps`, then open it again |
| Encode video on a PRO W7700, RX 9070 XT, RTX A2000 or RTX PRO 6000 | `windfall video ffmpeg -i in.mp4 -c:v hevc_videotoolbox -b:v 8M out.mp4` |
| The same, decoding on the card too | `windfall video ffmpeg -hwaccel videotoolbox -i in.mp4 -c:v hevc_videotoolbox -b:v 8M out.mp4` |
| Go back to the Pi's GPU for the desktop | `sudo windfall desktop off`, then restart |
| Remove everything | `sudo windfall uninstall`, then restart |

If macOS doesn't start, add `windfall=0` to `cmdline.txt` on the BOOT volume from another computer. [package/README.md](package/README.md) has the details: how the package works, switching the desktop, and starting with the card powered off.

### Ampere Altra (Malum)

Start from an Altra that already boots macOS with [macos-on-ampere](https://github.com/geerlingguy/macos-on-ampere). From the control machine, with the Altra running Linux and `amdgpu` loaded:

```sh
git submodule update --init malum/windfall
harness/astra-machine NAME SERIAL USB GPU    # adds the card's PCI address and BARs to the machine's config
harness/astra-gpu                            # the renderer without the card (llvmpipe) and the toolchain
harness/astra-polaris record                 # the card's recording, once per card (Polaris only)
harness/astra-polaris build                  # everything from Windfall, and the firmware from linux-firmware
harness/astra-pack --macos --desktop         # a boot payload that trusts the new Metal bundle
```

Boot that payload, then with macOS running:

```sh
harness/astra-polaris install
harness/astra-polaris start                       # once per boot: post and start the card
harness/astra-polaris boot MALUM_GPU_SCANOUT=16   # or: at every boot, with the desktop on its HDMI and the VGA
```

Add `MALUM_GPU_SCANOUT_ONLY=1` to `boot` for HDMI only. `harness/astra-polaris boot-off` goes back to drawing with the CPU.

### Card recording

To draw the desktop on a Polaris card, Windfall needs answers recorded once from Linux's amdgpu with the same card model. `harness/astra-polaris record` in macos-on-ampere writes `build/polaris/DEVICE-REV.rec`, which works on both hosts. RDNA cards need none. Don't commit recordings, firmware or VBIOS dumps.

## Architecture

- **Desktop:** [radeonsi](radeonsi/), Mesa's OpenGL driver for AMD cards, draws WindowServer's frames in its own process ([renderer/](renderer/)).
- **Metal compute:** a separate Metal device ([metal/](metal/)) compiles kernels with ACO, Mesa's shader compiler.
- **Kernel driver:** [kernel/](kernel/) owns the card's ring and memory. [hosts/](hosts/README.md) has what differs between the Pi and the Altra.
- **Card setup:** [amdgpu/](amdgpu/README.md) starts the card and handles firmware, power management and displays.

## Build

```sh
amdgpu/build.sh            # windfall-amdgpu (macos on a Mac, linux elsewhere, malum with ZIG=zig)
aco/build.sh               # windfall-aco and libpaco.a; needs LLVM 21+, meson, ninja, mako
package/build.sh           # the Pi 5 package on a Mac: everything here and the kernel module
metal/build.sh             # WindfallMetal.bundle on a Mac (metal/build-zig.sh without Apple's SDK)
ci/kernel/build.sh         # the kernel module for every host configuration, against stub KPIs
ci/pm_sim.sh [ROM]         # power management against a simulated register file and a VBIOS dump
ci/gfx10_sim.sh            # Navi 22 bring-up against a simulated card
ci/gfx11_sim.sh            # the same for Navi 32
ci/gfx12_sim.sh            # the same for Navi 48
ci/video_stream.sh         # what the video decoder reads from a stream's headers
radeonsi/build.sh linux    # radeonsi for Linux, run against a stand-in for the Navi 22 card
```

[radeonsi/README.md](radeonsi/README.md#changes-to-mesa-we-carry) lists our changes to Mesa.

## Why "Windfall"

Windfall apples are apples that fell out of a tree. Since this driver might let people use their older, unused GPUs and Pis together to run cleanly on Apple's OS, I thought that was a fun name.

## License

The repository is GPL-3.0-or-later (`LICENSE`). Code that is linked into Apple's kernel or processes (the kernel module, the Metal bundle, the radeonsi winsys and the headers they share) is MIT (`LICENSE-MIT`), marked with SPDX lines.

See `ACKNOWLEDGMENTS.md` for the projects Windfall learns from or downloads.

## See also

- **[Pectin](https://github.com/Cosmo/pectin)**: macOS on the Raspberry Pi 5, and where Windfall began
- **[Project Malum](https://github.com/Cam396/ProjectMalum)**: macOS 27 on the Raspberry Pi 5, and Pectin's sister project
- **[macOS on Ampere](https://github.com/geerlingguy/macos-on-ampere)**: macOS on the Ampere Altra, built on Project Malum
- **[AMDRadeonRDNA4](https://github.com/RX4Darwin/AMDRadeonRDNA4)**: a macOS driver for RDNA4 cards on x86 Hackintoshes
