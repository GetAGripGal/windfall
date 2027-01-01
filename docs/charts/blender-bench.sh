#!/bin/bash
# Renders our own scene (renderer/test/blender/scene.py) with Blender 4.2.0's Cycles, for the benchmark charts.
#
#   blender-bench.sh cpu DIR          all CPU cores
#   blender-bench.sh apple DIR        a Mac's own GPU
#   blender-bench.sh card DIR NAME    a card with Windfall, by a part of its name, such as "RX 9070 XT"
#
# Each renders 1920x1080 with 128 samples: once to compile the kernels, then RUNS times (3), of which the best counts.
# A GPU's picture is then compared with the CPU's, DIR/cpu.png. If that isn't there, the CPU renders it first, which can take
# long on a slow computer: copying cpu.png from another computer is fine.
#
# BLENDER: the program (/Applications/Blender.app/Contents/MacOS/Blender). WRAP: what loads Windfall into Blender on a stock Mac,
# such as "path/to/windfall-mac run". FULL_NAME: the card's whole name, if it isn't "Radeon NAME" or "NVIDIA NAME".
# RAYS: 1 traces rays with the card's ray tracing hardware, 0 without. Without it set, RTX cards and the RX 9000 series do.
#
# ANIMATION=1 renders a whole shot instead, for a long run: 70 frames of the film "Sprite Fright" at 2048x858 with 16 samples.
# The first time it downloads the shot (254 MB, 900 MB on the disk) to DIR/shot. FRAMES: part of it, such as 101-103, to try it out.
# "Sprite Fright" is by the Blender Studio, CC-BY 4.0: https://studio.blender.org/films/sprite-fright/
#
# Cycles keeps its fastest settings for Apple's GPUs: kernels compiled for the scene's own values, more paths at once and
# sorting in parts. A card gets the same ones here, by a name with "Apple" in it. It needs a Windfall with
# binary archives (PR 438), and one changed place in a copy of Cycles' kernel source, which this makes in DIR/kernel-source.
# Blender itself stays as it is.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
BLENDER=${BLENDER:-/Applications/Blender.app/Contents/MacOS/Blender} RUNS=${RUNS:-3} WRAP=${WRAP:-} ANIMATION=${ANIMATION:-}
SHOT=sprite_fright_030_0020_A.zip
# blender.org can ask for a browser. The second is a mirror that blender.org lists (NLUUG, Netherlands); the checksum is for both.
SHOT_FROM="https://download.blender.org/demo https://ftp.nluug.nl/pub/graphics/blender/demo"
SHOT_SUM=21ee25dfffc76030770b644de5fe897559aead064b384fba77166b71a9337791
what=${1:-} dir=${2:-} name=${3:-}
case $what in
cpu | apple) [ $# -eq 2 ] || what= ;;
card) [ $# -eq 3 ] || what= ;;
*) what= ;;
esac
[ -n "$what" ] || { sed -n '2,/^set/p' "$0" | sed '$d;s/^# \{0,1\}//'; exit 1; }
read -r -a wrap <<<"$WRAP"
for program in "$BLENDER" ${wrap[0]+"${wrap[0]}"}; do
  command -v "$program" >/dev/null || { echo "No program at $program: check BLENDER and WRAP." >&2; exit 1; }
done
mkdir -p "$dir"; dir=$(cd "$dir" && pwd)

kernel_source() {
  local from to="$dir/kernel-source" changed
  from=$(dirname "$BLENDER")/../Resources/4.2/scripts/addons_core/cycles/source
  [ -d "$from" ] || { echo "No Cycles source in $from. Is BLENDER 4.2's program inside its app?" >&2; exit 1; }
  rm -rf "$to"; cp -R "$from" "$to"; chmod -R u+w "$to"
  # With kernels compiled for just this scene, the Principled BSDF reads a parameter less than was written.
  perl -0pi -e 's/#ifdef __SUBSURFACE__\n(      uint4 data_subsurf = read_node\(kg, &offset\);\n)#endif\n/$1/' "$to/kernel/svm/closure.h"
  changed=$({ diff -rq "$from" "$to" || true; } | wc -l | tr -d ' ')
  [ "$changed" = 1 ] || { echo "$changed files changed instead of 1: is this Blender 4.2.0?" >&2; exit 1; }
}

# Downloads the shot and makes Blender 4.2's changes to it, once.
fetch_shot() {
  local zip="$dir/shot.zip" to="$dir/shot" from
  [ ! -e "$to/ready" ] || return 0
  for from in $SHOT_FROM; do
    [ ! -s "$zip" ] || break
    echo "Downloading the shot from $from"
    # A connection that breaks off goes on where it was.
    for _ in 1 2 3 4 5; do
      if curl -fL -C - -sS -o "$zip.part" "$from/$SHOT"; then mv "$zip.part" "$zip"; break; fi
      [ -s "$zip.part" ] || break
      sleep 3
    done
  done
  [ -s "$zip" ] || { echo "No download worked. Open ${SHOT_FROM%% *}/$SHOT in a browser, save it as $zip and start again." >&2; exit 1; }
  [ "$(shasum -a 256 "$zip" | cut -d' ' -f1)" = "$SHOT_SUM" ] || { echo "$zip has the wrong checksum. Delete it and start again." >&2; exit 1; }
  rm -rf "$to"; mkdir "$to"; unzip -q "$zip" -d "$to"
  mode=repair
  file=("$to/030_0020_A/lib/char/sprite/sprite.blend"); blender "$BLENDER"
  file=("$to/030_0020_A/lib/char/snail/snail.blend"); blender "$BLENDER"
  mode=settings file=("$to/030_0020_A/030_0020_A.lighting.blend"); blender "$BLENDER"
  touch "$to/ready"
}

# Everything Blender writes goes to DIR/log-MODE.txt, and the results to the screen too.
blender() {
  local log="$dir/log-$mode.txt" status=0
  # Cycles looks for --warm-up among the arguments: with it, the first start waits for the kernels made for an Apple GPU.
  "$@" -b --factory-startup ${file[0]+"${file[@]}"} --python-exit-code 1 --python "$here/$script" -- "$dir" "$mode" "$RUNS" "$name" --warm-up 2>&1 |
    tee "$log" | { grep --line-buffered '^\[bench\]' || true; } || status=$?
  [ $status = 0 ] || { tail -15 "$log"; echo "Blender ended with $status. All of its output: $log" >&2; exit $status; }
}

script=blender-bench.py picture=cpu.png file=()
if [ -n "$ANIMATION" ]; then
  script=blender-animation.py picture=cpu-animation.png
  fetch_shot
  file=("$dir/shot/030_0020_A/030_0020_A.lighting.blend")
fi
if [ "$what" != cpu ] && [ ! -s "$dir/$picture" ]; then
  echo "Rendering the CPU's picture to compare with."
  mode=picture; blender "$BLENDER"
fi
mode=$what
if [ "$what" = card ]; then
  kernel_source
  case $name in RTX* | GTX*) vendor=NVIDIA ;; *) vendor=Radeon ;; esac
  case $name in RTX* | 'RX 90'*) RAYS=${RAYS:-1} ;; *) RAYS=${RAYS:-0} ;; esac
  full=${FULL_NAME:-$vendor $name}
  full=${full//AMD /} # with "AMD" in the name Cycles builds other kernels, which read what an ARM Mac sends them from the wrong places
  # shellcheck disable=SC2086 # WRAP is a command with its arguments
  blender env "WINDFALL_NAME=Apple ($full)" "CYCLES_METALRT=$RAYS" "WINDFALL_RAYTRACING=$RAYS" CYCLES_METAL_ADAPTIVE_COMPILE=1 \
    "CYCLES_KERNEL_PATH=$dir/kernel-source" $WRAP "$BLENDER"
else
  blender "$BLENDER"
fi
