#!/bin/bash
# SPDX-License-Identifier: MIT
# Builds the tools for issue 319 on a Mac, into build/mac-desktop: windfall-probe.dylib, which only logs, windfall-desktop.dylib,
# which gives the window server the card, and windfall-displays. macOS's own programs are arm64e and take only a library that is, too.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="${1:-$HERE/../../build/mac-desktop}"
mkdir -p "$OUT"
FLAGS=(-mmacosx-version-min=26.0 -O2 -Wall -Wextra -Werror -fobjc-arc -framework Foundation -framework Metal)
xcrun clang -arch arm64 -arch arm64e "${FLAGS[@]}" -dynamiclib -framework IOSurface \
    -Wl,-U,_MTLCopyDeviceForRegistryID \
    -install_name @rpath/windfall-probe.dylib "$HERE/probe.m" -o "$OUT/windfall-probe.dylib"
xcrun clang -arch arm64 -arch arm64e "${FLAGS[@]}" -dynamiclib -framework IOKit -framework CoreFoundation -framework CoreVideo \
    -framework IOSurface -framework VideoToolbox -DTARGET_ALTRA=1 \
    -I"$HERE/../../include" -Wl,-U,_MTLCopyDeviceForRegistryID \
    -install_name @rpath/windfall-desktop.dylib "$HERE/desktop.m" -o "$OUT/windfall-desktop.dylib"
xcrun clang -arch arm64 "${FLAGS[@]}" -framework CoreGraphics "$HERE/displays.m" -o "$OUT/windfall-displays"
xcrun clang -arch arm64 -mmacosx-version-min=26.0 -O2 -Wall -fobjc-arc -framework AppKit -framework CoreVideo -framework IOSurface -framework Metal \
    -framework QuartzCore -framework VideoToolbox "$HERE/../mac/test_layers.m" -o "$OUT/windfall-3d-layers"
cp "$HERE"/{common,probe,desktop}.sh "$HERE/../mac/card.sh" "$OUT/"
codesign --force --sign - --timestamp=none "$OUT/windfall-probe.dylib" "$OUT/windfall-desktop.dylib" "$OUT/windfall-displays" "$OUT/windfall-3d-layers"
lipo -info "$OUT/windfall-probe.dylib"
