#!/bin/bash
# SPDX-License-Identifier: MIT
# Builds the two tools for issue 319 on a Mac, into build/mac-desktop: windfall-probe.dylib, which only logs, and
# windfall-displays. macOS's own programs are arm64e and take only a library that is, too.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="${1:-$HERE/../../build/mac-desktop}"
mkdir -p "$OUT"
FLAGS=(-mmacosx-version-min=26.0 -O2 -Wall -Wextra -Werror -fobjc-arc -framework Foundation -framework Metal)
xcrun clang -arch arm64 -arch arm64e "${FLAGS[@]}" -dynamiclib -framework IOSurface \
    -Wl,-U,_MTLCopyDeviceForRegistryID \
    -install_name @rpath/windfall-probe.dylib "$HERE/probe.m" -o "$OUT/windfall-probe.dylib"
xcrun clang -arch arm64 "${FLAGS[@]}" -framework CoreGraphics "$HERE/displays.m" -o "$OUT/windfall-displays"
cp "$HERE/probe.sh" "$OUT/"
codesign --force --sign - --timestamp=none "$OUT/windfall-probe.dylib" "$OUT/windfall-displays"
lipo -info "$OUT/windfall-probe.dylib"
