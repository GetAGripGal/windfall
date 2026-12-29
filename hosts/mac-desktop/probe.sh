#!/bin/bash
# SPDX-License-Identifier: MIT
# Loads windfall-probe.dylib into macOS's window server for ONE start, to see what it asks Metal for (issue 319).
# Beside it: windfall-probe.dylib and windfall-displays (build.sh). Needs SIP off. Run it over SSH from another computer:
# `once` logs the user out of the desktop, and unsaved work in open apps is lost.
#   ./probe.sh check   reads the settings, changes nothing
#   ./probe.sh once    the next start of the window server gets the library, then restarts it. The start after that hasn't got it
#   ./probe.sh log     what the library saw
#   ./probe.sh undo    restarts the window server without the library, and deletes the library's copy
# It doesn't change library validation or boot settings: if macOS refuses the library, `log` says so.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SERVICE=system/com.apple.WindowServer
LIB=/Library/windfall-probe.dylib
SETTING=/Library/Preferences/com.apple.security.libraryvalidation.plist
die() { echo "$*" >&2; exit 1; }
server() { pgrep -x WindowServer | head -1 || true; }
root() { [ "$(id -u)" = 0 ] || die "run it with sudo"; }

restart() { # and wait until a new one runs
    local old new
    old=$(server)
    launchctl kickstart -k "$SERVICE"
    for _ in $(seq 60); do
        sleep 1
        new=$(server)
        if [ -n "$new" ] && [ "$new" != "$old" ]; then echo "the window server runs again (process $new)"; return; fi
    done
    die "the window server didn't come back in 60 seconds: 'sudo $0 undo', then 'sudo shutdown -r now'"
}

case "${1:-}" in
check)
    sw_vers
    csrutil status
    nvram boot-args 2>/dev/null || echo "boot-args: none"
    if [ -f "$SETTING" ]; then defaults read "$SETTING"; else echo "library validation: on, as macOS sets it"; fi
    echo "window server: process $(server)"
    ;;
once)
    root
    csrutil status | grep -q 'status: disabled' || die "System Integrity Protection is on: macOS would ignore the library"
    [ -n "${SSH_CONNECTION:-}${WINDFALL_NO_SSH:-}" ] || die "run it over SSH: this ends the desktop's session (sudo --preserve-env=SSH_CONNECTION)"
    install -o root -g wheel -m 755 "$HERE/windfall-probe.dylib" "$LIB"
    launchctl debug "$SERVICE" --environment "DYLD_INSERT_LIBRARIES=$LIB"
    restart
    ;;
log)
    log show --last "${2:-10m}" --info --style compact \
        --predicate 'subsystem == "org.windfall.probe" OR eventMessage CONTAINS "windfall-probe"'
    ;;
undo)
    root
    restart
    rm -f "$LIB"
    ;;
*) sed -n '3,12s/^# \{0,1\}//p' "$0"; exit 2 ;;
esac
