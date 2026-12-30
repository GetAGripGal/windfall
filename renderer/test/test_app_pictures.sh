#!/bin/bash
# SPDX-License-Identifier: MIT
# Pictures that come back to the app on a copy engine beside the drawing (windfall #317), on a Mac without the card:
# test_app_pictures.c against the renderer, with nvidia_kernel.c in place of the driver extension. Once with one channel for all,
# once with WINDFALL_COPY_CHANNEL=0, and with a second channel.
# Usage: renderer/test/test_app_pictures.sh [malum_gpud of a WINDFALL_NVIDIA=1 build]
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
wf="$(cd "$here/../.." && pwd)"
gpud="${1:-$wf/build/renderer-nvidia/malum_gpud}"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
clang -dynamiclib -O2 -Wall -Wextra -Werror -I"$wf/include" "$here/nvidia_kernel.c" -framework IOKit -o "$work/kernel.dylib"
clang -O2 -Wall -Wextra -Werror -I"$wf/renderer/metal" "$here/test_app_pictures.c" -framework IOSurface -framework CoreFoundation -o "$work/pictures"
export RWA_ZINK=any WINDFALL_APP_LATER=1 STAND_IN="$work/kernel.dylib"
run() { # NAME TEXTURES beside|one [setting]: with a setting or one channel, no copies beside the drawing
    local blind=blind pictures=0
    if [[ "$3" = beside && $# = 3 ]]; then blind='' pictures=400; fi
    local log="$work/$1-$2.log"
    if ! env WINDFALL_NVIDIA_TEST="$3" ${4:+"$4"} "$work/pictures" "$gpud" 400 "$2" $blind > "$log" 2>&1 || ! grep -q "NVIDIA KERNEL: PASS.* $pictures pictures" "$log"; then
        echo "$1, $2 textures: WRONG"; tail -12 "$log"; return 1
    fi
    echo "$1: $(grep 'came after' "$log"); $(sed -n 's/.*PASS, //p' "$log")"
}
bad=0
for n in 1 2 3; do run "a second channel" $n beside & done
run "switched off" 2 beside WINDFALL_COPY_CHANNEL=0 &
run "one channel" 2 one &
for job in $(jobs -p); do wait "$job" || bad=1; done
if [ -x "$(dirname "$gpud")/test_pictures" ]; then # a build with WINDFALL_TESTS=1
    env WINDFALL_NVIDIA_TEST=beside DYLD_INSERT_LIBRARIES="$work/kernel.dylib" "$(dirname "$gpud")/test_pictures" 2>&1 | tee "$work/direct.log" || bad=1
    grep -q 'NVIDIA KERNEL: PASS.* 400 pictures' "$work/direct.log" || bad=1
fi
exit $bad
