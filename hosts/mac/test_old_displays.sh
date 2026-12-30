#!/bin/bash
# SPDX-License-Identifier: MIT
# `windfall-mac old-displays` against macOS's real list. It changes that list, so only on a Mac that is thrown away: GitHub's.
set -euo pipefail
[ -n "${GITHUB_ACTIONS:-}" ] || { echo "only on GitHub's Mac: this makes displays that macOS remembers" >&2; exit 1; }
HERE="$(cd "$(dirname "$0")" && pwd)"
OUT=$(mktemp -d)
FLAGS=(-arch arm64 -mmacosx-version-min=26.0 -O2 -Wall -Wextra -Werror -fobjc-arc -framework ApplicationServices -framework Foundation)
xcrun clang "${FLAGS[@]}" "$HERE/old_displays.m" -o "$OUT/windfall-old-displays"
xcrun clang "${FLAGS[@]}" "$HERE/test_old_displays.m" -o "$OUT/make"
cp "$HERE/windfall-mac" "$HERE/card.sh" "$OUT/"
cd "$OUT"
fail() { echo "FAILED: $*" >&2; ./windfall-mac old-displays || true; echo "as root:"; sudo ./windfall-old-displays || true; ls -l /Library/Caches/ColorSync || true; exit 1; }
wait_for() { # COUNT PATTERN: so many lines of the list match
    for _ in $(seq 15); do
        ./windfall-mac old-displays >now.txt
        [ "$(grep -c "$2" now.txt || true)" != "$1" ] || return 0
        sleep 1
    done
    fail "not $1 lines with '$2'"
}
sw_vers -productVersion
echo "== before"; ./windfall-mac old-displays | tee before.txt
# A connected one of Windfall's, which has to stay
./make display 10de >make.log 2>&1 & maker=$!
for _ in $(seq 10); do [ -s make.log ] && break; sleep 1; done
sudo ./make register "$(head -1 make.log)" 10de "$OUT/connected.icc"
# Two old ones as of an Nvidia card, one as of an AMD card, and one of another program's, which has to stay
sudo ./make register "$(uuidgen)" 10de "$OUT/a.icc"
sudo ./make register "$(uuidgen)" 10de "$OUT/b.icc"
sudo ./make register "$(uuidgen)" 1002 "$OUT/c.icc"
sudo ./make register "$(uuidgen)" 3456 "$OUT/theirs.icc"
wait_for 1 '^connected.*vendor 0x10de'
wait_for 3 '^old, Windfall'
wait_for 1 '^old  .*vendor 0x3456'
echo "== with old ones"; cat now.txt
ls ./*.icc >files-before.txt
theirs=$(awk '/vendor 0x3456/ { print $2 }' now.txt)
mine=$(./windfall-old-displays --ids | head -1)
echo "== refused"
! ./windfall-old-displays --forget no.backup "$mine" || fail "worked without root"
! sudo ./windfall-old-displays --forget no.backup "$mine" "$theirs" || fail "took another program's display"
[ ! -e no.backup ] || fail "a copy was made before the check"
wait_for 3 '^old, Windfall'
echo "== forget"; ./windfall-mac old-displays --forget
wait_for 0 '^old, Windfall'
wait_for 1 '^connected.*vendor 0x10de'
grep -q '^old  .*vendor 0x3456' now.txt || fail "the other program's display is gone"
ls ./*.icc | cmp files-before.txt - || fail "profile files changed"
ls -l old-displays-*.backup
./windfall-mac old-displays --forget | grep 'no old display'
kill $maker; wait $maker 2>/dev/null || true
echo "all good"
