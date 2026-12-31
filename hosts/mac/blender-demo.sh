#!/bin/bash
# SPDX-License-Identifier: MIT
# Opens Blender 4.2.0 with our own scene, set up so that the card in the dock renders and the Mac's own GPU draws the window.
# Also with System Integrity Protection on, given a driver that sign.sh signed: it uses a copy of Blender with another signature.
#   blender-demo.sh card      renders on the card, which has to run ('windfall-mac start')
#   blender-demo.sh mac       the same scene on the Mac's own GPU, to compare
#   blender-demo.sh setup     only downloads Blender (308 MB) and makes the copy; the others do that too if needed
# DIR: where all of it goes (~/windfall-test/blender-demo). WINDFALL: the package's folder (~/windfall-test/windfall-mac).
# F12 renders, with the time in large letters. SAMPLES: how many (1024). CHECK=1 renders one picture by itself, saves it with one of the window in DIR and quits.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
DIR=${DIR:-$HOME/windfall-test/blender-demo} WINDFALL=${WINDFALL:-$HOME/windfall-test/windfall-mac}
FROM=https://mirrors.ocf.berkeley.edu/blender/release/Blender4.2/blender-4.2.0-macos-arm64.dmg
SUM=241dbfa6dac2c3b5e15bb1c132e0fcf16f7bf6e5bf3959440b6c8052b7b26d08
APP=$DIR/Blender.app
die() { echo "$*" >&2; exit 1; }
case "${1:-}" in card | mac | setup) ;; *) sed -n '3,10s/^# \{0,1\}//p' "$0"; exit 2 ;; esac
mkdir -p "$DIR"

setup() {
    local dmg=$DIR/blender.dmg new=$DIR/new mnt=$DIR/mnt source changed
    if [ ! -f "$dmg" ]; then
        echo "Downloading Blender 4.2.0"
        curl -fL -C - -o "$dmg.part" "$FROM"
        mv "$dmg.part" "$dmg"
    fi
    [ "$(shasum -a 256 "$dmg" | cut -d' ' -f1)" = "$SUM" ] || die "$dmg has the wrong checksum. Delete it and start again"
    rm -rf "$new"; mkdir -p "$new" "$mnt"
    hdiutil attach -quiet -nobrowse -readonly -mountpoint "$mnt" "$dmg"
    cp -R "$mnt/Blender.app" "$new/" || { hdiutil detach -quiet "$mnt"; die "could not copy Blender"; }
    hdiutil detach -quiet "$mnt"
    # Blender's own signature has the hardened runtime, with which macOS keeps Windfall's library out. macOS allows the change only
    # before the first start.
    xattr -cr "$new/Blender.app"
    codesign --force --deep --sign - "$new/Blender.app" 2>/dev/null
    codesign --verify --deep "$new/Blender.app"
    # The same change to a copy of Cycles' kernel source as in docs/charts/blender-bench.sh, for kernels compiled for just the scene
    source=$new/Blender.app/Contents/Resources/4.2/scripts/addons_core/cycles/source
    cp -R "$source" "$new/kernel-source"
    chmod -R u+w "$new/kernel-source"
    perl -0pi -e 's/#ifdef __SUBSURFACE__\n(      uint4 data_subsurf = read_node\(kg, &offset\);\n)#endif\n/$1/' "$new/kernel-source/kernel/svm/closure.h"
    changed=$({ diff -rq "$source" "$new/kernel-source" || true; } | wc -l | tr -d ' ')
    [ "$changed" = 1 ] || die "$changed files changed instead of 1"
    rm -rf "$DIR/kernel-source" "$APP"
    mv "$new/kernel-source" "$DIR/"
    mv "$new/Blender.app" "$DIR/"
    rm -rf "$new"
    echo "Blender is ready in $DIR"
}
[ -d "$APP" ] || setup
[ "$1" != setup ] || exit 0

export BLENDER_USER_RESOURCES=$DIR/settings # not the ones of a Blender that is installed
export DEMO_SAMPLES=${SAMPLES:-1024} DEMO_CHECK=${CHECK:+$DIR/check-$1}
args=(--factory-startup --python "$HERE/blender-demo.py" -- "$1")
[ "$1" != mac ] || exec "$APP/Contents/MacOS/Blender" "${args[@]}" "Apple M"
[ -x "$WINDFALL/windfall-mac" ] || die "No Windfall package in $WINDFALL: set WINDFALL"
name=$(ioreg -rn WindfallAccelerator | sed -n 's/^.*"model" = "\(.*\)"$/\1/p' | head -1)
[ -n "$name" ] || die "The card isn't running: $WINDFALL/windfall-mac start"
case $name in *RTX* | *'RX 90'*) rays=1 ;; *) rays=0 ;; esac
echo "Blender renders on: $name. The first time, its kernels take minutes to compile."
# Cycles has its fastest settings only for a GPU with Apple in its name. --warm-up: the first render waits for them.
export WINDFALL_NAME="Apple ($name)" CYCLES_METALRT=$rays WINDFALL_RAYTRACING=$rays CYCLES_METAL_ADAPTIVE_COMPILE=1
export CYCLES_KERNEL_PATH=$DIR/kernel-source WINDFALL_COMPILE_JOBS=${WINDFALL_COMPILE_JOBS:-2}
exec "$WINDFALL/windfall-mac" run "$APP/Contents/MacOS/Blender" "${args[@]}" "$name" --warm-up
