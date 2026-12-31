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
# RAYS: 1 traces rays with the card's ray tracing hardware, 0 without. Without it set, RTX PRO cards and the RX 9000 series do.
#
# Cycles keeps its fastest settings for Apple's GPUs: kernels compiled for the scene's own values, more paths at once and
# sorting in parts. A card gets the same ones here, by a name with "Apple" in it. It needs a Windfall with
# binary archives (PR 438), and one changed place in a copy of Cycles' kernel source, which this makes in DIR/kernel-source.
# Blender itself stays as it is.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
BLENDER=${BLENDER:-/Applications/Blender.app/Contents/MacOS/Blender} RUNS=${RUNS:-3} WRAP=${WRAP:-}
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

# Everything Blender writes goes to DIR/log-MODE.txt, and the results to the screen too.
blender() {
  local log="$dir/log-$mode.txt" status=0
  # Cycles looks for --warm-up among the arguments: with it, the first start waits for the kernels made for an Apple GPU.
  "$@" -b --factory-startup --python-exit-code 1 --python "$here/blender-bench.py" -- "$dir" "$mode" "$RUNS" "$name" --warm-up 2>&1 |
    tee "$log" | { grep --line-buffered '^\[bench\]' || true; } || status=$?
  [ $status = 0 ] || { tail -15 "$log"; echo "Blender ended with $status. All of its output: $log" >&2; exit $status; }
}

if [ "$what" != cpu ] && [ ! -s "$dir/cpu.png" ]; then
  echo "Rendering the CPU's picture to compare with."
  mode=picture; blender "$BLENDER"
fi
mode=$what
if [ "$what" = card ]; then
  kernel_source
  case $name in RTX* | GTX*) vendor=NVIDIA ;; *) vendor=Radeon ;; esac
  case $name in 'RTX PRO'* | 'RX 90'*) RAYS=${RAYS:-1} ;; *) RAYS=${RAYS:-0} ;; esac
  # shellcheck disable=SC2086 # WRAP is a command with its arguments
  blender env "WINDFALL_NAME=Apple (${FULL_NAME:-$vendor $name})" "CYCLES_METALRT=$RAYS" "WINDFALL_RAYTRACING=$RAYS" CYCLES_METAL_ADAPTIVE_COMPILE=1 \
    "CYCLES_KERNEL_PATH=$dir/kernel-source" $WRAP "$BLENDER"
else
  blender "$BLENDER"
fi
