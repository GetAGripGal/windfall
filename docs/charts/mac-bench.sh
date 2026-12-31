#!/bin/bash
# Runs the charts' benchmarks on a stock Apple silicon Mac's own GPU, over SSH and without a display. Nothing gets installed:
# no sudo, no Homebrew, no settings changed. Everything it downloads and writes is in one folder, ~/mac-bench.
#
#   mac-bench.sh start [STEP...]  run in the background, so SSH may disconnect, and follow the log (Ctrl-C only stops following)
#   mac-bench.sh follow           follow the log again
#   mac-bench.sh stop             stop the run; a new start goes on after the last finished test
#   mac-bench.sh report           print the results. Geekbench's claim links are left out: they are in results/claim-links.txt
#   mac-bench.sh leftovers        list what to delete afterwards: the folder, and what macOS kept elsewhere for the tests
#
# Steps, in this order without any: charts geekbench video blender ai. Only by name: animation, games, big.
#   charts     llama-bench as in the charts: Llama 3.2 3B and 1B, Qwen4 35B A3B in both sizes (about 60 GB of downloads)
#   geekbench  Geekbench 7: Metal twice, CPU once. Each result is uploaded to browser.geekbench.com
#   video      4K H.264 and HEVC with VideoToolbox (video-bench.sh)
#   blender    our own scene with Blender 4.2.0's Cycles, on all CPU cores and on the GPU (blender-bench.sh)
#   animation  a long render: 70 frames of the film "Sprite Fright" on the GPU (blender-bench.sh with ANIMATION=1)
#   games      Godot's third-person shooter demo and vkQuake (435 MB of downloads). They open windows, so log in on the Mac's
#              desktop first, as the same user, and keep it unlocked. vkQuake runs only if its folder is in ~/mac-bench/quake
#   ai         the standard models of github.com/geerlingguy/ai-benchmarks, up to gpt-oss 120B (about 160 GB)
#   big        its larger ones, 142 to 404 GB each, where memory and disk allow
#
# The script deletes nothing. A model that would leave less than SPARE GB (100) of the disk free is skipped.
# DIR: another folder. REST: seconds between tests (60). WINDFALL: where the other scripts come from, to try a branch.
set -uo pipefail

DIR=${DIR:-$HOME/mac-bench} REST=${REST:-60} SPARE=${SPARE:-100}
REAL_HOME=$HOME
MARK="$DIR/.mac-bench" OUT="$DIR/results" LOG="$DIR/run.log"
WINDFALL=${WINDFALL:-https://raw.githubusercontent.com/geerlingguy/windfall/master}

LLAMA=b13537 # commit 3e09b6332, the one behind the charts' other llama.cpp results
LLAMA_SUM=1883b09f7d04f2236755a9659fba69641abf4ae68a5bdb84e2cf00ef054dd383
MACMON=v0.13.0
MACMON_SUM=e63335d335973f3651f8aeea5192a97dcc1199bbb035f0d87b5173badebdf44d
MAMBA=2.10.0-1
MAMBA_SUM=488515013ecdeb3756bb81439a58d612866abecd0b3f3bbbc69de5e31a04efff
FFMPEG_PACKAGE='ffmpeg=9.1.0=gpl*'
GEEKBENCH=https://geekbench-cdn.b-cdn.net/Geekbench-7.1.2-Mac.zip
BLENDER_IMAGE=https://mirrors.ocf.berkeley.edu/blender/release/Blender4.2/blender-4.2.0-macos-arm64.dmg
BLENDER_SUM=241dbfa6dac2c3b5e15bb1c132e0fcf16f7bf6e5bf3959440b6c8052b7b26d08
GODOT=https://github.com/godotengine/godot-builds/releases/download/4.8-stable/Godot_v4.8-stable_macos.arm64.zip
GODOT_SUM=dfeed8673bc0795672fd895cec7ec0b0a7fe11185b1bff75cfe9883af6f1868a
GODOT_DEMO=a82f15448e9b015440d3bbdf5e10801b260c4e9f # of github.com/godotengine/tps-demo
# Our own patched build of vkQuake 1.38.0 and LibreQuake 0.09-beta, behind the charts' other results. Another build or game data isn't comparable.
QUAKE_SUMS='f0fd47be1007474c1fd4e4e1c5fc8c5d2691af112e69ed699f792fc9a0a6f534  vkquake
08018cb7fc66908881dbae75fbf691125d3f3524fcfddc5c579e8e8877d46382  id1/pak0.pak
0123a39fe034a93cc69ff033f1f707a49d1f64c91833368d38d9a0c70892fe54  id1/pak1.pak
aef00b13bcc808adf15b85bef9ae67393d92be7ed5dfe41cad16fa809e4a4c5f  lib/libMoltenVK.dylib'

say() { printf '\n=== %s  %s\n' "$(date '+%H:%M:%S')" "$*"; }
die() { echo "$*" >&2; exit 1; }

# get URL FILE [SHA256]
get() {
  if [ ! -s "$2" ]; then
    curl -fL --retry 5 --retry-delay 5 -C - -sS -o "$2.part" "$1" || { echo "Download failed: $1"; return 1; }
    mv "$2.part" "$2"
  fi
  if [ -n "${3:-}" ] && [ "$(shasum -a 256 "$2" | cut -d' ' -f1)" != "$3" ]; then
    echo "Wrong checksum, kept as $2.bad: $1"; mv "$2" "$2.bad"; return 1
  fi
}

# What the tests can leave outside the folder: macOS keeps compiled shaders and some settings by program name.
traces() {
  local cache; cache=$(getconf DARWIN_USER_CACHE_DIR)
  find "$cache" "$REAL_HOME/Library/Caches" "$REAL_HOME/Library/Preferences" "$REAL_HOME/Library/Application Support" \
    "$REAL_HOME/Library/Saved Application State" "$REAL_HOME/Library/HTTPStorages" "$REAL_HOME/Library/Logs/DiagnosticReports" \
    -maxdepth 1 \( -iname '*geekbench*' -o -iname '*primatelabs*' -o -iname 'llama-bench*' -o -iname 'ffmpeg*' \
    -o -iname 'macmon*' -o -iname 'micromamba*' -o -iname '*blender*' \
    -o -iname '*godot*' -o -iname '*vkquake*' \) 2>/dev/null | sort
}

prepare() {
  [ "$(uname -s)/$(uname -m)" = Darwin/arm64 ] || die "This needs an Apple silicon Mac."
  [ "$(id -u)" != 0 ] || die "Run this as a normal user, not as root."
  command -v jq >/dev/null || die "This needs macOS 15 or later (jq is missing)."
  # vkQuake may have been copied there before the first start.
  if [ -e "$DIR" ] && [ ! -e "$MARK" ] && [ -n "$(ls -A "$DIR" | grep -vx quake)" ]; then die "$DIR exists and isn't from this script. Set DIR to another folder."; fi
  mkdir -p "$DIR"/{home,tmp,bin,models,results,done} || exit 1
  [ -e "$MARK" ] || { traces >"$DIR/traces-before.txt"; date >"$MARK"; }
}

# Finished runs can stay in the process list as zombies (Z) while "start" still follows the log.
running() { [ -s "$DIR/pid" ] && ps -o stat=,command= -p "$(cat "$DIR/pid")" | grep -v '^Z' | grep -q ' _run '; }

# Programs see a home folder of their own, so their settings and caches land in DIR.
contain() {
  export HOME="$DIR/home" CFFIXED_USER_HOME="$DIR/home" TMPDIR="$DIR/tmp"
  export XDG_CACHE_HOME="$HOME/.cache" XDG_CONFIG_HOME="$HOME/.config" XDG_DATA_HOME="$HOME/.local/share"
  export MAMBA_ROOT_PREFIX="$DIR/mamba" CONDA_PKGS_DIRS="$DIR/mamba/pkgs"
  cd "$DIR" || exit 1
}

free_gb() { df -g "$DIR" | awk 'NR == 2 { print $4 }'; }
memory_gb() { echo $(($(sysctl -n hw.memsize) / 1073741824)); }

# watched NAME COMMAND...: run it with its output in results/NAME.txt, and sample the power beside it
watched() {
  local name=$1 pid='' status; shift
  if [ -x bin/macmon ]; then bin/macmon pipe -s 0 -i 1000 >"tmp/$name.power" 2>/dev/null & pid=$!; fi
  "$@" 2>"tmp/$name.err" | tee "tmp/$name.out"
  status=${PIPESTATUS[0]}
  if [ -n "$pid" ]; then kill "$pid"; wait "$pid"; fi 2>/dev/null
  if [ "$status" != 0 ]; then
    echo "FAILED ($status):"; tail -15 "tmp/$name.err"
    { cat "tmp/$name.out"; echo "Failed ($status):"; tail -40 "tmp/$name.err"; } >"$OUT/$name.failed.txt"
    return 1
  fi
  mv "tmp/$name.out" "$OUT/$name.txt"
  [ ! -s "tmp/$name.power" ] || jq -rs 'map(select((.sys_power // 0) > 0)) | if length == 0 then empty else
    "Power, from the Mac'"'"'s own sensors: whole system at most \(map(.sys_power) | max | round) W, on average \(map(.sys_power) | add / length | round) W; GPU at most \(map(.gpu_power // 0) | max | round) W" end' \
    "tmp/$name.power" 2>/dev/null | tee "$OUT/$name.power.txt"
}

system_info() {
  local displays; displays=$(system_profiler SPDisplaysDataType)
  {
    echo "Date: $(date '+%Y-%m-%d %H:%M %Z')"
    echo "Model: $(sysctl -n hw.model)"
    echo "Chip: $(sysctl -n machdep.cpu.brand_string), $(sysctl -n hw.ncpu) CPU cores, $(sed -n 's/.*Total Number of Cores: //p' <<<"$displays" | head -1) GPU cores"
    echo "Memory: $(memory_gb) GB (GPU limit: $(sysctl -n iogpu.wired_limit_mb 2>/dev/null || echo unknown) MB, 0 is macOS's default)"
    echo "macOS: $(sw_vers -productVersion) ($(sw_vers -buildVersion))"
    echo "Power settings: $(pmset -g | awk '/powermode/ { printf "%s %s  ", $1, $2 }')"
    echo "Free disk space: $(free_gb) GB"
    echo "Load averages before the tests:$(uptime | sed 's/.*averages*://')"
    echo "Displays connected: $(grep -c 'Resolution:' <<<"$displays")"
    if [ "$(stat -f %Su /dev/console)" = "$(id -un)" ]; then echo "Desktop: this user is logged in"; else echo "Desktop: this user isn't logged in"; fi
  } | tee "$OUT/system.txt"
}

power_tool() {
  [ -x bin/macmon ] && return
  get "https://github.com/vladkens/macmon/releases/download/$MACMON/macmon-$MACMON-aarch64-apple-darwin.tar.gz" tmp/macmon.tgz "$MACMON_SUM" || return
  tar xzf tmp/macmon.tgz -C tmp || return
  # The tests run without it too.
  if tmp/macmon pipe -s 1 >/dev/null 2>&1; then mv tmp/macmon bin/macmon; else echo "Can't read this Mac's power sensors: no power numbers."; fi
}

llama() {
  [ -x "llama-$LLAMA/llama-bench" ] && return
  get "https://github.com/ggml-org/llama.cpp/releases/download/$LLAMA/llama-$LLAMA-bin-macos-arm64.tar.gz" tmp/llama.tgz "$LLAMA_SUM" &&
    tar xzf tmp/llama.tgz && [ -x "llama-$LLAMA/llama-bench" ]
}

skipped() { echo "Skipped: $2" | tee "$OUT/$1.failed.txt"; }

# bench NAME REPO PREFIX GB ARGS...: llama-bench on a model from Hugging Face, whose files start with PREFIX there
bench() {
  local name=$1 repo=$2 prefix=$3 gb=$4 folder='' list path size sum file first='' files=(); shift 4
  [ -e "done/$name" ] && { echo "$name: done before"; return; }
  say "$name ($gb GB)"
  if [ $((gb * 10)) -gt $(($(memory_gb) * 8)) ]; then skipped "$name" "too big for this Mac's memory."; return; fi
  case $prefix in */*) folder=/${prefix%/*} ;; esac
  list=$(curl -fsSL --retry 5 "https://huggingface.co/api/models/$repo/tree/main$folder" |
    jq -r --arg p "$prefix" '.[] | select(.type == "file" and (.path | startswith($p)) and (.path | endswith(".gguf"))) | [.path, .size, (.lfs.oid // "")] | @tsv' | sort)
  [ -n "$list" ] || { skipped "$name" "no $prefix*.gguf in $repo."; return 1; }
  while IFS=$'\t' read -r path size sum; do
    file="models/${path##*/}"
    if [ ! -s "$file" ]; then
      if [ "$(free_gb)" -lt $((size / 1000000000 + SPARE)) ]; then skipped "$name" "not enough free disk space."; return; fi
      echo "Downloading ${path##*/} ($((size / 1000000)) MB)"
      get "https://huggingface.co/$repo/resolve/main/$path" "$file" "$sum" || { skipped "$name" "the download failed."; return 1; }
    fi
    files+=("$file"); [ -n "$first" ] || first=$file
  done <<<"$list"
  cat "${files[@]}" >/dev/null # into the file cache
  sleep "$REST"
  watched "$name" "llama-$LLAMA/llama-bench" -m "$first" -ngl 99 "$@" && touch "done/$name"
}

charts() {
  llama || return
  # As on the M4 mini. The charts show pp512 and tg128.
  local args="-p 512,4096 -n 128 -r 5"
  bench charts-llama-3.2-1b-q8 bartowski/Llama-3.2-1B-Instruct-GGUF Llama-3.2-1B-Instruct-Q8_0 2 $args -v
  # What Metal offers this chip, such as the M5's matrix units ("has tensor")
  [ ! -s tmp/charts-llama-3.2-1b-q8.err ] || grep -hE 'ggml_metal.*(GPU name|GPU family|has |tensor API|recommended)' tmp/charts-llama-3.2-1b-q8.err | sort -u >"$OUT/metal.txt"
  bench charts-llama-3.2-3b-q4 bartowski/Llama-3.2-3B-Instruct-GGUF Llama-3.2-3B-Instruct-Q4_K_M 2 $args
  bench charts-qwen4-35b-iq2 unsloth/Qwen4-35B-A3B-GGUF UD-IQ2_XXS/ 24 $args
  bench charts-qwen4-35b-q4 unsloth/Qwen4-35B-A3B-GGUF UD-Q4_K_M/ 36 $args
}

geekbench_app() {
  [ -d "Geekbench 7.app" ] && return
  say "Downloading Geekbench"
  get "$GEEKBENCH" tmp/geekbench.zip && ditto -x -k tmp/geekbench.zip tmp/geekbench || return
  codesign --verify --deep "tmp/geekbench/Geekbench 7.app" || { echo "Geekbench's signature is wrong."; return 1; }
  mv "tmp/geekbench/Geekbench 7.app" .
}

geekbench() {
  local tool="Geekbench 7.app/Contents/Resources/geekbench7" kind run name
  geekbench_app || return
  for run in metal-1 metal-2 cpu; do
    name=geekbench-$run
    [ -e "done/$name" ] && { echo "$name: done before"; continue; }
    say "$name"; sleep "$REST"
    case $run in cpu) kind="--cpu" ;; *) kind="--gpu Metal" ;; esac
    # Geekbench Pro asks whether to upload the result, and without an answer it asks forever, which fills the disk.
    watched "$name" "$tool" $kind <<<Y >"tmp/$name.log" || { cat "$OUT/$name.failed.txt"; continue; }
    # A claim link lets anyone take the result into their account, so it stays out of the log and the report.
    grep -Eo 'https://[^ ]*claim[^ ]*' "$OUT/$name.txt" | sed "s|^|$name: |" >>"$OUT/claim-links.txt"
    sed -i '' '/claim/d' "$OUT/$name.txt"
    cat "$OUT/$name.txt"
    touch "done/$name"
  done
}

video() {
  [ -e done/video ] && { echo "video: done before"; return; }
  if [ ! -x mamba/envs/ffmpeg/bin/ffmpeg ]; then
    say "Downloading ffmpeg"
    get "https://github.com/mamba-org/micromamba-releases/releases/download/$MAMBA/micromamba-osx-arm64" bin/micromamba "$MAMBA_SUM" || return
    chmod +x bin/micromamba
    bin/micromamba create -y -q --no-rc -n ffmpeg --override-channels -c conda-forge "$FFMPEG_PACKAGE" || return
  fi
  export FFMPEG="$DIR/mamba/envs/ffmpeg/bin/ffmpeg"
  get "$WINDFALL/docs/charts/video-bench.sh" bin/video-bench.sh && bash bin/video-bench.sh fetch clips || return
  say "video"; sleep "$REST"
  watched video bash bin/video-bench.sh videotoolbox clips && touch done/video
}

blender_app() {
  local ok=0
  [ -d Blender.app ] && return
  say "Downloading Blender"
  get "$BLENDER_IMAGE" tmp/blender.dmg "$BLENDER_SUM" || return
  mkdir -p tmp/blender-image
  hdiutil attach -quiet -nobrowse -readonly -mountpoint "$DIR/tmp/blender-image" tmp/blender.dmg || return
  rm -rf tmp/Blender.app
  ditto tmp/blender-image/Blender.app tmp/Blender.app && ok=1
  hdiutil detach -quiet "$DIR/tmp/blender-image" || hdiutil detach -quiet -force "$DIR/tmp/blender-image"
  [ $ok = 1 ] && mv tmp/Blender.app .
}

blender_files() {
  local file
  blender_app || { skipped "$1" "couldn't get Blender 4.2.0."; return 1; }
  # blender-bench.sh finds its scene from its place in the repository.
  for file in docs/charts/blender-bench.sh docs/charts/blender-bench.py docs/charts/blender-animation.py renderer/test/blender/scene.py; do
    mkdir -p "windfall/${file%/*}"
    get "$WINDFALL/$file" "windfall/$file" || { skipped "$1" "couldn't get $file."; return 1; }
  done
}

blender() {
  local what name
  blender_files blender || return
  # The CPU goes first: its picture is what the GPU's is compared with.
  for what in cpu apple; do
    name=blender-$what
    [ -e "done/$name" ] && { echo "$name: done before"; continue; }
    say "$name"; sleep "$REST"
    BLENDER="$DIR/Blender.app/Contents/MacOS/Blender" watched "$name" bash windfall/docs/charts/blender-bench.sh "$what" "$OUT/blender" &&
      touch "done/$name"
  done
}

animation() {
  local name=blender-animation
  blender_files "$name" || return
  [ ! -e "done/$name" ] || { echo "$name: done before"; return; }
  say "$name"; sleep "$REST"
  ANIMATION=1 BLENDER="$DIR/Blender.app/Contents/MacOS/Blender" watched "$name" bash windfall/docs/charts/blender-bench.sh apple "$OUT/blender" &&
    touch "done/$name"
}

# within SECONDS COMMAND...: run it, but stop it after that time
within() {
  local left=$1 pid; shift
  "$@" & pid=$!
  while kill -0 $pid 2>/dev/null; do
    if [ "$left" -le 0 ]; then kill $pid; wait $pid 2>/dev/null; echo "Stopped: it took too long."; return 1; fi
    sleep 1; left=$((left - 1))
  done
  wait $pid
}

# The main screen: size in points, pixels per point, highest refresh rate
screen() {
  osascript -l JavaScript -e 'ObjC.import("AppKit"); const s = $.NSScreen.mainScreen; const f = s.frame.size;
    [f.width, f.height, s.backingScaleFactor, s.maximumFramesPerSecond].join(" ")' 2>/dev/null
}

godot_files() {
  local file
  if [ ! -d Godot.app ]; then
    say "Downloading Godot"
    get "$GODOT" tmp/godot.zip "$GODOT_SUM" && ditto -x -k tmp/godot.zip tmp/godot || return
    codesign --verify --deep tmp/godot/Godot.app || { echo "Godot's signature is wrong."; return 1; }
    mv tmp/godot/Godot.app .
  fi
  if [ ! -d tps-demo ]; then
    say "Downloading Godot's demo"
    get "https://github.com/godotengine/tps-demo/archive/$GODOT_DEMO.tar.gz" tmp/tps-demo.tgz &&
      tar xzf tmp/tps-demo.tgz -C tmp && mv "tmp/tps-demo-$GODOT_DEMO" tps-demo || return
  fi
  for file in benchdraws.gd benchdraws.tscn; do get "$WINDFALL/docs/charts/godot/$file" "tps-demo/$file" || return; done
  # Windowed, without vsync, FSR 2. The demo's own defaults are full screen, vsync and MetalFX.
  local settings="$HOME/Library/Application Support/Godot/app_userdata/Godot Third-Person Shooter Demo"
  mkdir -p "$settings" && get "$WINDFALL/docs/charts/godot/settings.ini" "$settings/settings.ini" || return
  if [ ! -e done/godot-import ]; then
    say "Importing Godot's demo"
    within 900 Godot.app/Contents/MacOS/Godot --path tps-demo --import >tmp/godot-import.log 2>&1 || { tail -15 tmp/godot-import.log; return 1; }
    touch done/godot-import
  fi
}

# The first run compiles shaders and doesn't count.
godot_runs() {
  local run out
  for run in warm-up 1 2 3; do
    out=$(within 180 Godot.app/Contents/MacOS/Godot --path tps-demo --windowed --resolution 1280x720 --rendering-driver metal res://benchdraws.tscn -- secs=20 2>&1)
    grep -q '^BENCH .* fps' <<<"$out" || { echo "Godot gave no result:"; tail -20 <<<"$out"; return 1; }
    grep -E '^BENCH' <<<"$out" | sed "s/^BENCH/Run $run:/"
  done
}

# quake_run NAME ARGS...: one timedemo. vkQuake doesn't quit after it, so stop it once the result is in its log.
quake_run() {
  local name=$1 log="$HOME/Library/Application Support/vkQuake/qconsole.log" out="$DIR/tmp/quake.log" pid left=180 line size; shift
  mkdir -p "${log%/*}"; : >"$log"
  (cd quake && exec ./vkquake -nosound -condebug "$@" +vid_vsync 0 +host_maxfps 0 +vid_fsaa +r_ssao +r_oit +r_rtshadows +timedemo demo1) >"$out" 2>&1 & pid=$!
  while line=$(cat "$log" "$out" | tr -d '\r' | grep -aE '[0-9]+ frames +[0-9.]+ seconds +[0-9.]+ fps' | head -1); [ -z "$line" ]; do
    if [ $left -le 0 ] || ! kill -0 $pid 2>/dev/null; then
      kill $pid 2>/dev/null; wait $pid 2>/dev/null
      echo "$name: vkQuake gave no result:"; tail -20 "$out"; return 1
    fi
    sleep 1; left=$((left - 1))
  done
  kill $pid 2>/dev/null; wait $pid 2>/dev/null
  size=$(cat "$out" "$log" | grep -aoE 'swapchain images with size \([0-9]+, [0-9]+\)' | tail -1 | grep -oE '[0-9]+, [0-9]+')
  echo "$name: $line, drawn at ${size:-an unknown size}"
  [ "$size" = "1920, 1080" ]
}

quake_runs() {
  local run scale width height good=0 status=0
  read -r width height scale _ <<<"$(screen)"
  # Over Screen Sharing it sometimes opens a window instead, which isn't comparable.
  for run in warm-up 1 2 3 4 5 6; do
    if quake_run "Full screen, run $run" -fullscreen -width 1920 -height 1080 +vid_desktopfullscreen 1; then
      [ $run = warm-up ] || good=$((good + 1))
    else echo "  That run doesn't count: it wasn't 1920x1080."; fi
    [ $good -lt 3 ] || break
  done
  [ $good -ge 3 ] || { echo "Fewer than three full-screen runs count."; status=1; }
  # The window's size is in points. On a 1920x1080 screen it's less high, because of the menu bar.
  case ${scale:-1} in 2) width=960 height=540 ;; *) width=1920 height=1080 ;; esac
  for run in warm-up 1 2 3; do
    quake_run "In a window, run $run" -window -width $width -height $height
  done
  echo "Settings: $(cat "$HOME/Library/Application Support/vkQuake/qconsole.log" | tr -d '\r' | grep -aoE '"(vid_fsaa|r_ssao|r_oit|r_rtshadows)" is "[^"]*"' | tr '\n' ' ')"
  return $status
}

games() {
  local awake name
  if [ "$(stat -f %Su /dev/console)" != "$(id -un)" ]; then skipped games "log in on this Mac's desktop as $(id -un) first."; return 1; fi
  if grep -q 'CGSSessionScreenIsLocked.*Yes' <<<"$(ioreg -n Root -d1)"; then skipped games "the screen is locked. Unlock it first."; return 1; fi
  : >"$OUT/games.failed.txt" # from an earlier try
  caffeinate -d & awake=$! # keeps the display on
  echo "Main screen (points wide, points high, pixels per point, Hz): $(screen)" | tee "$OUT/games-screen.txt"
  name=games-godot
  if [ -e "done/$name" ]; then echo "$name: done before"
  elif ! godot_files; then skipped "$name" "couldn't prepare Godot or its demo."
  else say "$name"; sleep "$REST"; watched "$name" godot_runs && touch "done/$name"; fi
  name=games-vkquake
  if [ -e "done/$name" ]; then echo "$name: done before"
  elif [ ! -x quake/vkquake ]; then skipped "$name" "no vkQuake in $DIR/quake."
  elif ! (cd quake && shasum -a 256 -c <<<"$QUAKE_SUMS"); then skipped "$name" "$DIR/quake isn't the version behind the charts."
  else say "$name"; sleep "$REST"; watched "$name" quake_runs && touch "done/$name"; fi
  kill $awake
}

# The options of github.com/geerlingguy/ai-benchmarks
AI_ARGS="-n 128 -p 512,4096 -pg 4096,128 -r 2"

ai() {
  llama || return
  bench ai-tinyllama-1.1b TheBloke/TinyLlama-1.1B-1T-OpenOrca-GGUF tinyllama-1.1b-1t-openorca.Q4_K_M 1 $AI_ARGS
  bench ai-llama-3.2-3b bartowski/Llama-3.2-3B-Instruct-GGUF Llama-3.2-3B-Instruct-Q4_K_M 2 $AI_ARGS
  bench ai-llama-2-7b TheBloke/Llama-2-7B-GGUF llama-2-7b.Q4_K_M 5 $AI_ARGS
  bench ai-llama-2-13b TheBloke/Llama-2-13B-GGUF llama-2-13b.Q4_K_M 8 $AI_ARGS
  bench ai-deepseek-r1-14b unsloth/DeepSeek-R1-Distill-Qwen-14B-GGUF DeepSeek-R1-Distill-Qwen-14B-Q4_K_M 9 $AI_ARGS
  bench ai-gpt-oss-20b unsloth/gpt-oss-20b-GGUF gpt-oss-20b-Q4_K_M 12 $AI_ARGS
  bench ai-qwen3-30b-a3b bartowski/Qwen_Qwen3-30B-A3B-GGUF Qwen_Qwen3-30B-A3B-Q4_K_M 19 $AI_ARGS
  bench ai-llama-3.1-70b bartowski/Meta-Llama-3.1-70B-Instruct-GGUF Meta-Llama-3.1-70B-Instruct-Q4_K_M 43 $AI_ARGS
  bench ai-gpt-oss-120b unsloth/gpt-oss-120b-GGUF Q4_K_M/ 63 $AI_ARGS
}

big() {
  llama || return
  bench ai-qwen3-235b-a22b unsloth/Qwen3-235B-A22B-Instruct-2507-GGUF Q4_K_M/ 142 $AI_ARGS
  bench ai-hermes-3-405b bartowski/Hermes-3-Llama-3.1-405B-GGUF Hermes-3-Llama-3.1-405B-Q4_K_M/ 243 $AI_ARGS
  bench ai-deepseek-r1-671b bartowski/DeepSeek-R1-GGUF DeepSeek-R1-Q4_K_M/ 404 $AI_ARGS
}

run() {
  local step
  contain
  say "This Mac"; system_info
  power_tool
  for step in "$@"; do "$step"; done
  say "Finished. Ctrl-C, then print the results with: bash $0 report"
}

report() {
  local f name
  [ -s "$OUT/system.txt" ] || die "No results in $DIR."
  ! running || echo "(still running)"
  for f in "$OUT"/system.txt "$OUT"/metal.txt "$OUT"/charts-*.txt "$OUT"/geekbench-*.txt "$OUT"/video*.txt "$OUT"/blender*.txt "$OUT"/games*.txt "$OUT"/ai-*.txt; do
    name=$(basename "$f" .txt)
    case $name in *.power) continue ;; *.failed) [ ! -e "$DIR/done/${name%.failed}" ] || continue ;; esac
    [ -s "$f" ] || continue
    printf '\n### %s\n\n' "$name"
    sed "s|$REAL_HOME|~|g" "$f" # a home folder has the user's name in it
    [ ! -s "$OUT/$name.power.txt" ] || { echo; cat "$OUT/$name.power.txt"; }
  done
  [ ! -s "$OUT/claim-links.txt" ] || printf '\nGeekbench claim links, not for publishing, are in %s\n' "$OUT/claim-links.txt" >&2
}

leftovers() {
  [ -e "$MARK" ] || die "$DIR isn't from this script."
  ! running || echo "Still running. First: bash $0 stop"
  echo "To remove everything, delete these (copy the results first):"
  echo "$DIR ($(du -sh "$DIR" | cut -f1))"
  # Only what wasn't there before the first start.
  traces | grep -vxFf "$DIR/traces-before.txt"
  return 0
}

what=${1:-}; [ $# = 0 ] || shift
case $what in
start)
  prepare
  ! running || die "Already running. See it with: bash $0 follow"
  [ $# -gt 0 ] || set -- charts geekbench video blender ai
  for step in "$@"; do case $step in charts | geekbench | video | blender | animation | games | ai | big) ;; *) die "No such step: $step" ;; esac; done
  touch "$LOG"
  # In a process group of its own, so that Ctrl-C doesn't reach it and "stop" ends all of it. caffeinate keeps the Mac awake until then.
  set -m
  nohup caffeinate -is /bin/bash "$0" _run "$@" >>"$LOG" 2>&1 </dev/null &
  echo $! >"$DIR/pid"
  set +m
  echo "Running in the background, also after you disconnect. Ctrl-C only stops following. Log: $LOG"
  exec tail -n 0 -F "$LOG" ;;
_run) run "$@" ;;
follow) exec tail -n 40 -F "$LOG" ;;
stop)
  running || die "Not running."
  kill -- "-$(cat "$DIR/pid")" && echo "Stopped." ;;
report) report ;;
leftovers) leftovers ;;
*) sed -n '2,/^set/p' "$0" | sed '$d;s/^# \{0,1\}//'; exit 1 ;;
esac
