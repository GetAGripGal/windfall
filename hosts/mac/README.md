# Windfall on a stock Mac

For an Apple silicon Mac with the card in a Thunderbolt or USB4 dock: Metal compute, and a second
display on the card. **Runs on an M4
Mac mini** (macOS 27.2.1, ADT-UT3G dock) with an RX 9070 XT since 2026-12-26, and a PRO W7700, an RX 6700 XT, an RX 580, an RX 460 and an RTX 3060 since 2026-12-28,
an RTX PRO 6000 Blackwell Max-Q since 2026-12-29, an RTX A2000 12GB since 2026-12-30 and an RTX 3080 Ti since 2026-12-31: `start` and `test` pass on all nine, and Godot ran for two hours on the RX 9070 XT and for 30 minutes on the PRO W7700. [Sleep and restarts](#sleep-restarts-and-the-docks-power) are handled, but long sleeps don't work yet. Pectin and Malum have Windfall's driver in their own kernel;
a stock Mac can't, so here the same interface ([windfall_abi.h](../../include/windfall_abi.h)) is a DriverKit
extension, and `windfall-amdgpu` and the Metal device work on it as they are.

**Needs:** macOS 26 or later, an RX 9070 XT, RX 7700 XT, PRO W7700, RX 6700 XT, RX 580, RX 460, RTX 3060, RTX A2000 12GB, RTX 3080 Ti or RTX PRO 6000 Blackwell Max-Q, and a dock that passes PCIe through (an ADT-UT3G
does; comma.ai's chestnut, as shipped, does not), with a power supply that is enough for the card.

**Experimental:** The RX 7700 XT (AMD `1002:747e`, revision `ff`) uses the Navi 32 path.
Use the driver extension and `windfall-amdgpu` from the same build. Other revisions of `747e`
are excluded. On an M5 MacBook Air with macOS 27.2.1 and a Thunderbolt 3 dock,
the 12 GB RX 7700 XT passed `./windfall-mac test` (Metal blits and compute) on
2027-01-01. It also ran Minecraft 26.2 through MoltenVK and passed the Blender 4.2
Cycles benchmark's image check. HDMI 2.1 output failed on this setup. DisplayPort and
sleep/resume remain untested on this card. After a clean disconnect, unplugging
the Thunderbolt dock and reconnecting it made Windfall start the card again
automatically. All Metal checks passed, and Llama 3.2 1B still ran on the
Radeon. See [llama.cpp on the RX 7700 XT](#llamacpp-on-the-rx-7700-xt)
for the Metal settings and benchmark results.

## Install

[The main README](../../README.md#apple-silicon-mac-thunderbolt-or-usb4-dock) has the steps, from turning System Integrity Protection (SIP) off to connecting the card. More about them:

- `hosts/mac/package.sh` builds `windfall-mac.tar.gz` on a Mac with Xcode, and the "Mac extension" workflow has one for each change as an artifact (a zip
  around the tar.gz). Pushing a tag such as `v0.1.1` has the workflow publish a release with that version.
- The extension is signed ad hoc, and macOS loads such a driver only with SIP off, unless you [sign it yourself](#with-sip-on). Leave SIP off only while Windfall is installed.
  After `uninstall` and `csrutil enable`, `csrutil status` should say `enabled`.
- Without the icon: `./windfall-mac status` says whether the driver has the card, and `./windfall-mac start` starts it. It needs no password. The Mac doesn't run the card's VBIOS,
  so Windfall reads it from the card's ROM chip. If it says that it can't, `./windfall-mac start VBIOS` takes [a file](../../README.md#save-the-cards-vbios).

## The icon in the menu bar

`install` also opens `Windfall.app`, a fan in a box in the menu bar: the box is filled while the card runs, pale without a card, and a triangle takes its place if something went wrong. It works on an M4 mini
with a PRO W7700 (macOS 27.2.1, 2026-12-31): the card connects without a click after a restart, and is stopped cleanly before one. Plugging the dock in and out is only tested on GitHub's virtual Mac, with a stand-in for the card.

- **Connect** and **Disconnect** are `windfall-mac start` and `stop`. Disconnect before you unplug the dock. It first names the programs that have the card open, because they get errors.
- **Connect Automatically** connects the card as soon as macOS finds it: when you plug the dock in, and after a login. The app then opens at login. It asks about this once, when it first opens.
  A card that you disconnected stays so until you plug it in again. If the Mac goes down while the card starts, this turns itself off.
- If Windfall can't read the card's VBIOS, the app asks for a file with it, once. It keeps a copy for each card in `~/Library/Application Support/Windfall/VBIOS`.
- While the card is connected, the menu shows how busy it is and its temperature, every two seconds while it is open. `./windfall-amdgpu load` or `./windfall-nvidia load` prints the same.
- While the card is connected, [the Mac doesn't go to sleep by itself](#sleep-restarts-and-the-docks-power). Disconnect allows that again.
- It only starts and stops the card. Programs still need `windfall-mac run`, `draw` or `video`, or [`list on`](#the-card-in-the-list-of-every-app), and a second display `desktop`.
- It uses the folder that you ran `install` from, so keep that. If you move it, run `install` again there. In Downloads, Desktop or Documents, macOS asks whether Windfall may read it.
- Quitting the icon leaves the card as it is. For a start with options, such as `--clocks max` or `--monitor any`, use Terminal; the icon shows that card, too.

## With SIP on

Works on an M4 MacBook Air (macOS 27.2.1) whose SIP has never been off, with an RTX PRO 6000 in a dock (2026-12-31). macOS loads a driver extension with SIP on if it is signed with an Apple Developer account and has a provisioning profile that
allows it. A paid account can make one for its own Macs without asking Apple. Others can't use such a build:
[issue 321](https://github.com/geerlingguy/windfall/issues/321) has what a release for everyone needs.

In [Certificates, Identifiers & Profiles](https://developer.apple.com/account/resources):

1. Certificates: "Apple Development", if you have none. Xcode makes one: Settings, Accounts, Manage Certificates, +. Its private key has to be in the keychain
   of the Mac you sign on, which needn't be the one with the card.
2. Devices: add the Mac that has the card, platform macOS. `system_profiler SPHardwareDataType | grep Provisioning` on it prints its ID.
3. Identifiers: two App IDs with explicit bundle IDs.
   - `org.windfall.mac` with "System Extension".
   - `org.windfall.mac.driver` with "DriverKit (development)", "DriverKit PCI (development)" and "DriverKit Allow Any UserClient (development)".
4. Profiles: "macOS App Development" for `org.windfall.mac`, and "DriverKit App Development" for `org.windfall.mac.driver`, both with the certificate and the
   Mac from above. A profile doesn't learn of later changes to its App ID: make a new one then.

Bundle IDs are unique across all accounts, so `org.windfall.mac` works for one account only. For another one, replace it in `hosts/mac` and build the package yourself.

Then, in the package's folder. This needs no Xcode, and can be done on another Mac:

```sh
./sign.sh "Apple Development" ~/Downloads/DRIVER.provisionprofile ~/Downloads/APP.provisionprofile
```

GitHub can do that for each build, too. Export the certificate with its key from Keychain Access as a `.p12` with a long password, and set four secrets in the
repository: `MAC_DEV_P12`, `MAC_DEV_DRIVER_PROFILE` and `MAC_DEV_APP_PROFILE` (the files in base64), and `MAC_DEV_P12_PASSWORD`. The "Mac extension"
workflow then also has the artifact `windfall-mac-signed`, encrypted with that password because everyone can download it:

```sh
openssl enc -d -aes-256-cbc -pbkdf2 -iter 600000 -in windfall-mac-signed.tar.gz.enc | tar xz
```

If the Mac has a Windfall driver that was installed with SIP off, run `./windfall-mac uninstall` before you turn SIP on. After that, install and start as above.
A MacBook asks whether to allow a new accessory when you connect the dock: unlock it and allow that. Keep the lid open and the charger connected while the card
runs, because closing the lid is [a sleep](#sleep-restarts-and-the-docks-power).
The profiles hold your name and your Macs' IDs, and so does the signed `Windfall.app`: don't publish them. They expire after a year.

The driver profile can lack "DriverKit Allow Any UserClient" if the app's profile has "DriverKit UserClient Access" for `org.windfall.mac.driver`. macOS then lets only
`Windfall.app` open the driver. `windfall-mac` has launchd start the app's helper when a program needs the card: it makes the calls for the program and shares the card's memory with it.
Programs in the App Sandbox can't reach the helper. `WINDFALL_CONNECT=helper` before `windfall-mac` takes this way with any build, for tests; the helper writes to
`/tmp/windfall-helper.log`. On an M4 mini with SIP off, Llama 3.2 3B
then writes 143.8 instead of 145.4 tokens/s with a PRO W7700, and vkQuake runs at 521 instead of 524 fps with an RTX 3080 Ti. The checks, video and a second display work, too. A build
that only the app may open has run just on GitHub's virtual Mac, with a stand-in for the card. Untested: unplugging the dock while a program uses the card this way.

What works with SIP on. ✅ ran on that MacBook Air; the rest is from Apple's documentation, macOS's code and tests without a card:

| | With SIP on |
|---|---|
| `install`, `start`, `test` | ✅ All checks pass |
| `desktop`, a second display on the card | ✅ 1920x1080 at 60 Hz on DisplayPort, at 58 to 60 fps while most of it moves |
| `monitor` | Should work: it only talks to the driver |
| `run` with llama.cpp | ✅ `llama-server` writes 292 tokens/s with Llama 3.2 3B Q4_K_M, over a 1,449-token answer |
| `draw` with vkQuake | ✅ 286 fps in a window at 1920x1080 |
| Geekbench 7 | ✅ As a copy with another signature (below): [356,362](https://browser.geekbench.com/v7/gpu/565537) in Metal, against 357,621 on an M4 mini with SIP off |
| `run`, `draw` and `video` with other programs without the hardened runtime, such as Homebrew's ffmpeg and HandBrakeCLI | Should work: such programs load the library. ffmpeg loaded a test library |
| Blender 4.2 with Cycles on the card | ✅ As a copy with another signature, which [`blender-demo.sh`](blender-demo.sh) makes. The Mac's own GPU draws the window. 1,024 samples of our scene take 7.1 s |
| Hardened apps as they are: Geekbench 7, Blender, HandBrake's app | No: macOS leaves the library out without a word. A copy with another signature takes it. Untested for HandBrake. An app that allows both `DYLD` variables and other makers' libraries works as it is |
| `list on`, the card in every app's list | No. macOS protects `/Library/GPUBundles` and lets only its own service write there, which takes nothing but Apple's and Nvidia's plug-ins |
| [The whole desktop](../mac-desktop/README.md) drawn by the card | No. WindowServer loads no library from outside |

To give a copy of an app another signature, do it before the copy's first start, because macOS can refuse the change later. Sign each program in it: `codesign --deep`
alone leaves out those in `Resources`, and Geekbench 7 has the one that computes there. In a new folder with the copy:

```sh
APP="Geekbench 7.app"
xattr -cr "$APP"
find "$APP/Contents" -type f | while IFS= read -r f; do if file -b "$f" | grep -q Mach-O; then codesign --force --sign - "$f"; fi; done
codesign --force --deep --sign - "$APP"
WINDFALL_DEFAULT_DEVICE=1 PACKAGE/windfall-mac run "$PWD/$APP/Contents/Resources/geekbench7" --gpu-list
```

## llama.cpp on the RX 7700 XT

On 2027-01-01 we tested Llama 3.2 3B Instruct Q4_K_M on the M5 MacBook Air
over a 40 Gb/s Thunderbolt 3 link. We used llama.cpp `4ad6576f` with
[Windfall's Metal patch and kernels](../../metal/llama.cpp). The Radeon ran
all 29 layers and used WMMA for matrix multiplication and Flash Attention.

| Device | Prompt, 512 tokens (tokens/s) | Generation, 128 tokens (tokens/s) |
|---|---:|---:|
| RX 7700 XT | 1,936.53 ± 10.46 | 124.34 ± 0.31 |
| M5 GPU | 498.33 ± 25.81 | 19.13 ± 3.12 |
| M5 CPU, 4 threads | 47.91 ± 2.10 | 14.96 ± 2.97 |

These are means and standard deviations over five runs of each test.
From the Windfall package directory, with the patched `llama-bench` on
`PATH` and `MODEL` set to the GGUF file, run:

```sh
WINDFALL_DEFAULT_DEVICE=1 GGML_METAL_DEVICE_NAME='RX 7700 XT' \
GGML_METAL_SIMDGROUP_REDUCTION=1 GGML_METAL_SIMDGROUP_MM=1 \
GGML_METAL_MUL_MM_WMMA=1 GGML_METAL_NO_RESIDENCY=1 \
./windfall-mac run llama-bench -m "$MODEL" -ngl 99 -p 512 -n 128 -r 5
```

For the M5 GPU, run the same `llama-bench` command directly without the
environment variables or wrapper. For the CPU, also replace `-ngl 99` with
`-ngl 0 -dev none -t 4`.

We also tested the patched `llama-server` with OpenCode. Llama 3.2 3B Instruct,
Qwen3.5 4B and 9B, and Ajax 9B (all Q4_K_M) answered text prompts and returned
valid tool calls with a 32,768-token context. We disabled thinking and vision.
Use `--models-max 1` in router mode and stop other Radeon inference processes
first. [Windfall allocates VRAM per process](../../metal/README.md), so two
processes can overwrite each other's buffers.

Llama 3.2 1B Q8_0 on the Radeon averaged 5,666.60 ± 46.50 tokens/s for a
512-token prompt, 5,337.96 ± 4.92 for a 4,096-token prompt and 197.90 ± 0.52
for generation over five runs.

Multi-GPU acceleration ran with `GGML_METAL_DEVICE_NAME='RX 7700 XT,Apple M5'`
and `-ts 1/1` on Llama 3.2 3B. Over three runs it averaged 896.05 ± 241.93
tokens/s for the prompt and 23.32 ± 27.64 for generation. Both GPUs took
part, but splitting a model that fits in the Radeon's memory is slower than
leaving it there.

Geekbench 7.1.2 Metal scored [154,049](https://browser.geekbench.com/v7/gpu/569345)
with memory clock held high; a second run scored 153,746. Blender 4.2.0 Cycles
rendered the benchmark scene in 7.30 s (1,051.7 samples per minute, ray
tracing off) and passed the picture comparison. Both were measured on the
same M5 MacBook Air on 2027-01-01.

## An Nvidia card

An RTX 3060 needs no VBIOS file and no password: `./windfall-mac start` downloads Nvidia's firmware the first time (61 MiB, from
linux-firmware) and leaves `windfall-nvidia serve` ([nvidia/README.md](../../nvidia/README.md)) running in the background, because the
card's firmware wants somebody to answer it.

- For benchmarks, `./windfall-mac start --clocks max` keeps the card in its fastest state. llama.cpp also wants
  `GGML_METAL_SIMDGROUP_MM=1 GGML_METAL_NVIDIA=1`.
- Run `./windfall-mac stop` before you switch the dock off or install another version. A card that wasn't stopped keeps a part of its
  memory locked; the next `start` [resets it](#sleep-restarts-and-the-docks-power).
- Without it, `serve` asks for the fastest state while a program draws frame after frame, or while large parts of a second display change,
  until two seconds after that. A program that hardly loads the card gets it for five seconds.
- `./windfall-nvidia monitor` shows the card's power, temperature and clocks each second while it runs.
- The log is `/tmp/windfall-nvidia.log`. `./windfall-nvidia identify` only reads: which chip it is, and whether firmware is loaded.
- 3D works in single programs, as below. `draw --direct` works too: `windfall-3d-window` and vkQuake ran full screen on a 30 Hz monitor. The first two runs of a program stutter while its shaders are compiled.
- `draw --direct` needs a picture as large as the monitor's mode. With another size the program is an ordinary full-screen one, and slower.
- `package.sh` includes Nvidia's shader compiler only if `rustc`, `bindgen` and `cbindgen` are there.

An RTX A2000 12GB starts the same way, in 1.8 s, passes all 165 checks of `test` and started again after a `stop` (2026-12-30, 23ba285).
Metal has 11,862 MiB of its VRAM. It idles at 7 W and 50 °C without `--clocks max`. llama.cpp takes it to its 70 W limit, which lowers its clock
from 1890 to about 1300 MHz. vkQuake runs at 254 fps at 1920x1080 with `--direct` and at 183 in
a window (162 without the copy engine of its own, below; earlier that day macOS once gave the window only 60 pictures a second, the cause is unknown), Godot's demo at 92 at 1280x720. Qwen4 35B (IQ2_XXS) writes 33 tokens/s with `GGML_METAL_BF16=1` and
`-ot per_layer_token_embd=CPU`, as it is larger than the card's memory. Larger models run on the card and the M4's GPU together
([Multi-GPU acceleration](../../metal/llama.cpp#multi-gpu-acceleration)). A second display at 1920x1080 and 30 Hz (a JetKVM on its Mini DisplayPort) showed all 30 pictures a
second. The card reached 74 °C at most. The driver also accepts an RTX A4000, which is untested on a Mac.
Chess, SuperTuxKart, UZDoom and 0 A.D. draw right on it, too ([3D](#3d-unfinished)). UZDoom is slower than on the M4's own GPU.

An RTX 3080 Ti starts the same way, in 1.6 s (2026-12-31, 338bf35 and f492d3d), and passes all checks of `test`:

- Metal has 11,912 MiB of its VRAM. llama.cpp took it to 385 W and 70 °C, so check the dock's power supply.
- Qwen4 35B (IQ2_XXS) reads a prompt at 999 tokens/s and writes 59.7, with the same two settings as on the RTX A2000.
- vkQuake runs at 524 fps at 1920x1080 with `--direct`, on an MSI G241 at 144 Hz on its DisplayPort, and Godot's demo at 140 at 1280x720 in a window.
- With one monitor on HDMI and one on DisplayPort, `--monitor dp` picks the second.
- It encodes and decodes [video](#video-encoding-and-decoding).

An RTX PRO 6000 Blackwell Max-Q starts the same way, with two more firmware files (2026-12-29, 2a0942b):

- It starts in 1.6 to 1.7 s, passes all 165 checks of `test`, and started again after a `stop`.
- Metal has 97,254 MiB of its VRAM. The Mac's CPU reaches 254 MiB of that, as macOS maps 256 MiB of the card.
- For llama.cpp, add `GGML_METAL_CHUNK=44 GGML_METAL_ADD_NORM=1`.
  Without them Llama 3.2 3B Q4_K_M writes 298 tokens/s instead of 328 (2026-12-31; 338 since PR 483).
- Qwen3-Next 80B A3B UD-IQ3_XXS (33.1 GB) runs in the card's memory with `GGML_METAL_BF16=1` as well: 1700 tokens/s for a prompt of 512,
  1631 for one of 2048, and it writes 108.6. Without `GGML_METAL_BF16=1` it writes 14.8. Measured with `WINDFALL_EARLY=0`, which
  gives Llama 3.2 3B less than 1%.
- Llama 3.1 70B Q4_K_M (39.6 GiB) runs in the card's memory on a mini with 32 GB: llama.cpp itself stays under 1 GB. It loads in 28 s.
- 3D works in single programs: vkQuake 636 fps at 1920x1080 straight to a monitor on the card (`draw --direct`) and 260 in a window, and Godot's shooter demo 147 at 1280x720 in a window. Godot's first two runs are slower while its shaders are compiled.
- A monitor on its DisplayPort outputs works as [a second display](#a-display-on-the-card): an MSI G241 at 1920x1080 and 60 Hz,
  55 to 56 frames a second for full-screen movement. vkQuake ran on it full screen with `draw --direct`: the monitor showed 60 frames a second
  and the picture was right. At 144 Hz, vkQuake put 142.7 new pictures a second on it.
- [The whole desktop](../mac-desktop/README.md) drawn by it works, too, as a trial.
- `serve` takes the first monitor it finds on the card's DisplayPort connectors, also an HDMI one behind an adapter.
- Without `--clocks max` it idles at 16 to 19 W and 36 to 47 °C, with it at 88 W and 64 °C. Large changes on the
  second display raise its clocks by themselves, for as long as they last: a full-screen copy then takes 2.5 ms instead of up to 11.7.
- Video is untested on a Mac.

## Sleep, restarts and the dock's power

**Sleep isn't reliable.** On an M4 mini with an RTX A2000 (2026-12-30) the card came back from sleeps of a few seconds, but not from one of
half a minute or from one of a few minutes: the dock's connection to the card stayed down until its USB4 cable was unplugged or its power switched. A restart with the card running
worked. No AMD card has run this yet.

A sleeping Mac turns the connection to the dock off, and the card's firmware doesn't survive that. So `start` leaves `windfall-keeper`
in the background:

- Before the Mac sleeps it stops the card, and on wake it starts the card again with the same options. It waits up to a minute for the dock.
- Before the Mac restarts or shuts down it stops the card too. After a restart, run `start` yourself.
- The Mac doesn't go to sleep by itself while the card is started. The Apple menu's Sleep still works, so run `stop` before you use it, and if
  the card doesn't come back, unplug the dock's USB4 cable for a few seconds, plug it in and run `start`. Switching the dock's power helps too. `start --sleep yes` allows sleep once no program has used the card for a minute.
- Programs that use the card get errors once it stops. Start them again after the wake, `desktop` and `draw` too.
- The log is `/tmp/windfall-keeper.log`.

A card that wasn't stopped, because a program was killed or a start failed half-way, no longer needs its power switched: the next `start` resets
it first. How depends on the card:

| Card | Reset |
|---|---|
| Nvidia | a function reset over PCI, or else a reset of the bus |
| RX 9070 XT, PRO W7700, RX 7700 XT | the card's own reset (mode 1), then the driver restores its PCI configuration |
| RX 6700 XT, RX 580, RX 460 | a reset of the bus |

If `start` fails twice, switch the dock's power off and on.

## A display on the card

An RX 9070 XT can show a second display of the Mac's on its HDMI port. The Mac's own GPU draws it and the card copies the
frames, 57 a second for full-screen movement at 1280x720. A PRO W7700 does the same with a passive HDMI adapter, and at 1920x1080 on
a DisplayPort monitor. macOS draws that display 60 times a second, also with the monitor at 144 Hz. The code for an RX 6700 XT, RX 580 and RX 460 is there, but has only run against simulated cards on this path; on the Pi
their monitors work. In Terminal on the Mac's desktop, not over SSH:

```sh
./windfall-amdgpu modeset --mode 1280x720@60 --fw firmware   # one that display-edid lists
./windfall-amdgpu desktop --fps 60
```

If the card needs a VBIOS file, put `WINDFALL_ROM=FILE` before both. An RX 580's or 460's modes stop at 340 MHz (2560x1440 at 60 Hz, 3840x2160 at 30 Hz).

An RTX 3060's HDMI port does the same at 57 frames a second, and an RTX A2000 at 59 to 60 since `desktop` asks macOS for pictures at twice the
monitor's rate (2026-12-30; the other cards haven't run that yet). The monitor is set when the card starts:

```sh
./windfall-mac stop
./windfall-mac start --monitor any --mode 1280x720@60   # --monitor hdmi or dp for one of several; without --mode its own best
./windfall-mac desktop
```

The second display has the monitor's own rate, 60 Hz at least. While another monitor of the Mac's runs at 60 Hz, macOS may draw only 60 pictures
a second for all of them: on an RTX PRO 6000 with a 144 Hz monitor, full-screen movement was at 60 a second with an LG at 60 Hz beside it, and
at 133 with `desktop --only yes`, which turns the Mac's own monitors off meanwhile.

The RTX 3060's DisplayPort outputs are untested on a Mac. Those of an RTX PRO 6000, an RTX A2000 and an RTX 3080 Ti work with `--monitor dp`. On an AMD card with several
monitors, `modeset --connector N` picks one; `display-edid` lists them.

`./windfall-mac desktop --only yes` (AMD: `windfall-amdgpu desktop --only`) also turns the Mac's own displays off until it ends. That
is for a Mac you see over the card's monitor or Screen Sharing. If a display doesn't come back, plug it in again or log out.

The Mac's own GPU draws all of that. In a trial, an RTX 3060 draws the whole desktop itself: [../mac-desktop](../mac-desktop/README.md).

macOS asks once to allow screen recording for Terminal. After Ctrl-C macOS still lists the display until the next run.
`desktop` wakes the Mac's own display and keeps it awake: after it slept, macOS sent no picture of any virtual display, and
the monitor stayed black. `desktop` says so when that happens; log out and in again, or restart the Mac.

If all displays stall for a moment every 5 seconds, `./windfall-mac old-displays` lists the displays that macOS remembers: older versions of
`desktop` could add one at each start. With `--forget` it removes the disconnected ones that `desktop` made, never a real monitor. It first
copies macOS's list to a file beside it, and needs your password.

## Video encoding and decoding

`./windfall-mac video PROGRAM` runs a program in which macOS's VideoToolbox finds the encoder and decoder of an RX 9070 XT or an Nvidia card, for H.264 and HEVC (8 bits,
and HEVC with 10 bits to decode). It also works on a PRO W7700. The RX 7700 XT passed
8-bit H.264 and HEVC encoding and decoding. Of Nvidia's cards only the RTX 3080 Ti has done it on a Mac so far.

```sh
./windfall-mac video ffmpeg -hwaccel videotoolbox -i in.mp4 -c:v hevc_videotoolbox -b:v 20M -tag:v hvc1 -c:a copy out.mp4
./windfall-mac video HandBrakeCLI -i in.mp4 -o out.mp4 -e vt_h265 -b 20000 --enable-hw-decoding videotoolbox
```

On an M4 mini (2026-12-30, the RTX 3080 Ti and the PRO W7700 on 2026-12-31), in 4K frames per second with [video-bench.sh](../../docs/charts/video-bench.sh) and HandBrakeCLI 1.12.0:

| | RX 9070 XT | PRO W7700 | RTX 3080 Ti | The M4's own |
|---|---:|---:|---:|---:|
| Encode H.264 | 124.4 | 104.3 | 83.2 | 60.6 |
| Encode HEVC | 78.1 | 144.8 | 74.6 | 58.1 |
| Decode H.264 | 94.6 | 94.3 | 88.7 | 154.2 |
| Decode HEVC | 94.7 | 95.5 | 123.8 | 160.8 |
| HandBrakeCLI, H.264 to H.264, both on the card | 54.9 | | | 62.7 |
| HandBrakeCLI, H.264 to HEVC, both on the card | 43.5 | | | 60.9 |

On an M5 MacBook Air with a Thunderbolt 3 dock (2027-01-01), in 4K frames per second.
`video-bench.sh` used FFmpeg 9.1, 8-bit video and a 20 Mbit/s target for encoding.
Each result is the faster of two 600-frame runs. The Windfall video service logged
both codecs on the RX 7700 XT's VCN 4.0 block.

| Test | RX 7700 XT | M5 media engine |
|:---|---:|---:|
| Encode H.264 | 104.5 | 71.9 |
| Encode HEVC | 143.8 | 68.9 |
| Decode H.264 | 83.8 | 226.3 |
| Decode HEVC | 29.4 | 239.4 |

- Retests on 2027-01-01 after the Thunderbolt link dropped and the dock was
  power-cycled used a restarted video service. They confirmed all 600 HEVC
  frames on the Radeon's VCN 4.0 block at 29.0 and 28.4 fps. Holding the memory
  clock at 1,124 MHz gave 26.9 to 27.0 fps, so that did not explain the lower
  HEVC decode rate against the PRO W7700's 95.5 fps.
- After the dock reconnect, the old video service reported `no room for
  3840x2160` until it was restarted. Stop and start the card after a dock
  disconnect; reconnecting the dock alone lets the keeper restart the card
  but leaves the old video service behind.
- The Mac has an encoder and decoder of its own, so a program that works doesn't prove that the card did it. `/tmp/windfall-video.log` has a line for
  each stream on the card, or `/tmp/windfall-nvidia.log` with an Nvidia card.
- With an AMD card, the first `video` starts a service (`windfall-amdgpu video`) that owns the card's video block until `./windfall-mac stop`.
- Pictures go through shared memory and the host window, because programs reach only 32 MiB of the card's memory in a dock. The service copies each
  one to VRAM before it is encoded: HEVC ran at 16.8 fps when the encoder read them from the Mac's memory.
- With an Nvidia card, `start` has the service already. All 600 pictures of both 4K clips came out of the RTX 3080 Ti as software decodes them.
  HandBrake is untested on it.
- HandBrake's app works too, when it is started this way and not from the Dock:
  `./windfall-mac video /Applications/HandBrake.app/Contents/MacOS/HandBrake`. Open it normally once before, for macOS's question about a downloaded
  app. It encodes in sandboxed helpers: `video` passes the plug-in on to those, and the service listens in their containers. Tested with 1.12.0's
  preset "H.265 Apple VideoToolbox 2160p 4K"; hardware decoding (off in HandBrake's settings) and H.264 are untested in the app.
- Programs in macOS's `/usr/bin` can't be started this way: they are arm64e and can't load the plug-in, which is arm64.
- [How it works](../../package/README.md#video-encoding-and-decoding), and options for ffmpeg.

## Good to know

- **While it is installed, any program on the Mac can control the card.** A driver extension can't ask whether a client is
  root. The card reaches only the memory the driver gave it: the Mac's IOMMU stops everything else.
- Unplugging the dock ends the programs that use the card. Run `./windfall-mac stop` first.
- After an update of the extension, macOS keeps the old driver running for as long as it has the card, although it lists the new one as active.
  Unplug the dock's USB4 cable for a few seconds, switch its power off and on, or restart the Mac. `install`, `start` and `status` say so.
- Only one driver can have the card. Uninstall tinygrad's TinyGPU extension first; with SIP off,
  `sudo systemextensionsctl uninstall 9YG3G8543N org.tinygrad.tinygpu.driver2` does it.
- `status` says "No card has the driver" although the dock is connected: check the card's own power cables first.
- The M4 mini maps 256 MiB of the RX 9070 XT's memory, which is enough: Metal can use 15.2 GiB of it.
- Log: `log stream --predicate 'eventMessage CONTAINS "windfall:"'`.
- Without [`list on`](#the-card-in-the-list-of-every-app), Metal lists the card to no app. `./windfall-mac run PROGRAM` adds it to one program's list, by a library that macOS loads
  into it ([metal_devices.m](metal_devices.m)). macOS ignores the library in its own programs. Apps with the
  hardened runtime take it while SIP is off: Geekbench 7 lists the card. llama.cpp works this way, with [Windfall's patch](../../metal/llama.cpp):
  `WINDFALL_DEFAULT_DEVICE=1 ./windfall-mac run llama-bench -m MODEL -ngl 99`.

## The card in the list of every app

**Works on an RTX A2000** on the M4 mini, macOS 27, since 2026-12-30, with SIP off; other cards are untested. Ordinary, hardened and sandboxed programs
list the card and compute on it, also when opened from the Finder and several at once, and Geekbench 7 lists it.

`./windfall-mac list on` installs Windfall's Metal plug-in for the whole Mac. From then on, while the card runs, apps list it however they are started.
It asks for your password, because the plug-in goes into `/Library/GPUBundles`. `list off` or `uninstall` takes it out again.

- The card is for computing here; it can't draw a window. The Mac's own GPU stays the default, but the card is first in the list, so a
  program that takes the first GPU, or an external one, and wants to draw with it fails. Then run `list off`.
- Games don't get the card, and macOS's own programs can't load the plug-in. Programs that insist on Apple's or their own maker's signature (library validation) refuse it
  too. `WINDFALL_SYSTEM=0` hides the card from one program, `1` shows it to a game.
- A program that was open before `start` is told that a GPU was added. After `stop` and another `start`, quit and reopen the programs that used the card.
- After you install another version, run `list on` again.

How it works: the driver extension publishes an `IOAccelerator` that names the plug-in while the card runs, and Metal looks for just that
([issue 320](https://github.com/geerlingguy/windfall/issues/320)). No kernel extension is needed.

## 3D (unfinished)

Not on an RX 580 or 460: there the renderer needs a recording of the card from Linux.

`package.sh --3d` also builds the renderer that draws apps' 3D on the card. Tested on an RX 9070 XT and a PRO W7700 with our own programs,
Godot (Metal) and vkQuake (Vulkan, through MoltenVK), on an RX 6700 XT with our own programs and Godot in a window, and on an RTX 3060 with all of them in a window. With `vid_vsync 2`, vkQuake runs at an even 60 fps at 1280x720, also full screen on the
card's own monitor. Without vsync it's slower than on the M4: it mostly waits for macOS to give back an image to draw into.

On the RX 7700 XT (M5 MacBook Air, 2027-01-01), Minecraft 26.2 runs through
MoltenVK. Godot 4.8 starts on the card but cannot create its Forward+
pipelines and reports `Shader was generated for a newer Apple GPU`; the same
demo runs on the M5's own GPU. vkQuake is untested on this card because
Windfall's patched 1.38.0 build is not publicly distributed.

- `WINDFALL_DEFAULT_DEVICE=1 ./windfall-mac draw ./windfall-3d-test` draws off screen and checks the pixels.
- `WINDFALL_DEFAULT_DEVICE=1 ./windfall-mac draw ./windfall-3d-window` draws in a window. macOS puts the screen together on
  the Mac's own GPU, so each frame goes from the card to the Mac, and back if the window is on the card's monitor.
- `WINDFALL_DEFAULT_DEVICE=1 ./windfall-mac draw ./windfall-3d-layers --out card.ppm` has Core Animation, which also draws the macOS
  desktop, draw windows, shadows and text on the card, off screen. Without `draw` it runs on the Mac's own GPU; `--compare` tells the two pictures apart.
- `draw --direct` skips that for a program that fills the card's monitor at exactly its resolution (`--full --screen card`),
  while `windfall-amdgpu desktop` (Nvidia: `windfall-mac desktop`) runs. macOS doesn't draw the pointer, menus or alerts over it.

For Java programs, set `WINDFALL_KEEP_SIGNAL_HANDLERS=1` before `draw` so HotSpot can
handle faults in compiled code. With this and `WINDFALL_DEFAULT_DEVICE=1` in a Prism
Launcher wrapper for Java, vanilla Minecraft 26.2 started on the RX 7700 XT with the
game arguments `--graphicsBackend vulkan`. Check `Using graphics device:` in
`logs/latest.log` to verify which GPU Minecraft selected.

`draw` lists the card once, as the device that draws. A program that also computes on the card, like Blender with Cycles, needs `WINDFALL_BOTH=1` too: then the
card's computing device is in the list as well. Tested on an RX 9070 XT.

In a 4K window an AMD card's renderer can run out of the Mac's memory that it may use, 160 of the 256 MiB that all programs on the card share (`/tmp/windfall-3d.log` says
"out of VRAM"). `AC_WINDFALL_GTT_MB=640` before `draw` lets it take all that is free, until that renderer ends. On the RX 9070 XT, Blender's window then took 24 instead of 30 ms a frame,
but with 256, and the video service running beside it, the memory ran out again and nothing was gained.

Apple's own programs take no library from outside, so Chess runs as a copy with another signature (tested on an RTX A2000):

```sh
cp -R /System/Applications/Chess.app Chess-copy.app && codesign --force --deep --sign - Chess-copy.app
WINDFALL_DEFAULT_DEVICE=1 ./windfall-mac draw Chess-copy.app/Contents/MacOS/Chess -ApplePersistenceIgnoreState YES
```

An RTX 3060 runs vkQuake at 304 fps at 1920x1080 with `--direct`, in a window at 170 fps and at 2560x1440 at 105 fps, and Godot's demo at 105 fps at 1280x720, less in the first two runs
while shaders compile. The CPU reaches only 204 MiB of its memory in the dock, and writes there at 0.66 GB/s, so what the CPU writes goes
through the Mac's memory, and what each draw reads stays on the card. The driver's half of each draw runs in a CPU thread
of its own, which is the limit in Godot's scenes with many draws; `WINDFALL_APP_THREADS=0` turns that thread off (Godot: 81 fps).

`WINDFALL_APP_TIMES=5` makes the renderer write to `/tmp/windfall-3d.log`, every 5 seconds, how long the card took for each kind of
pass, and how much went over the dock for it. It also says why a command buffer's results went back to the app at once, not in the background.

On Nvidia cards, a finished picture goes back to the Mac on a copy engine of its own, while the card draws the next
one (windfall #317). It needs a driver extension of the same version or newer; with an older one, and when `windfall-mac start` finds no such engine
that works, the copy takes its turn with the drawing, as before. `WINDFALL_COPY_CHANNEL=0` before the program chooses that way,
to compare. On an RTX A2000, vkQuake runs at 183 fps in a 1920x1080 window with it and at 162 without it. On an RTX PRO 6000 Blackwell,
1920x1080 pictures that are drawn off screen come back at 405 a second instead of 342. Other cards are untested.

## Files

- [accel.hpp](accel.hpp): the ring, the fences and the allocator, as in `kernel/windfall_accel.cpp`, without DriverKit. For an Nvidia card, its channels.
  [test.sh](test.sh) runs it against a made-up card on any computer.
- [dext/](dext/): the driver around it: BARs, host window, bus mastering (off until `gfx-init` hands over the ring; an Nvidia card
  has it from the start, because its firmware works from the host window).
- [keeper.cpp](keeper.cpp): the background program, with what it does and when in [keeper.hpp](keeper.hpp). [test_keeper.sh](test_keeper.sh) runs it
  with `windfall-mac` on a Mac without a card.
- [card.sh](card.sh): which renderer draws on the card, and its settings, for `windfall-mac draw` and `../mac-desktop/desktop.sh`.
- [app/](app/): `Windfall.app`, which macOS wants around a driver extension, with [the icon in the menu bar](app/menu.mm).
- [sign.sh](sign.sh): signs it with your own account. [test_sign.sh](test_sign.sh) runs it with a made-up certificate, and [sign_ci.sh](sign_ci.sh) runs it on GitHub.

The way the extension is built, signed and installed follows tinygrad's TinyGPU (MIT).
- [stand_in/](stand_in/): the driver with memory in place of the card, for a virtual Mac. [try.sh](stand_in/try.sh) checks there which programs list it. [menu.sh](stand_in/menu.sh) clicks through the icon's menu there. [helper.sh](stand_in/helper.sh) checks there that programs reach the driver through the app when macOS refuses them.
