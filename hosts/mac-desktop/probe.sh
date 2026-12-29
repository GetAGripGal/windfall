#!/bin/bash
# SPDX-License-Identifier: MIT
# Loads windfall-probe.dylib into macOS's window server for ONE start, to see what it asks Metal for (issue 319).
# Beside it: windfall-probe.dylib and windfall-displays (build.sh). Needs SIP off. Run it over SSH from another computer:
# `once` logs the user out of the desktop, and unsaved work in open apps is lost.
#   ./probe.sh check   reads the settings, and tries the library in one harmless program of Apple's (atos). Changes nothing
#   ./probe.sh allow   switches library validation off for the whole Mac, so that Apple's programs take the library
#   ./probe.sh forbid  switches it on again, as macOS has it
#   ./probe.sh once    the next start of the window server gets the library, then restarts it. The start after that hasn't got it
#   ./probe.sh log     what the library saw
#   ./probe.sh undo    restarts the window server without the library, deletes the library's copy, and does `forbid`
# No boot setting is changed. If macOS refuses the library, the window server runs without it and `log` says so.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SERVICE=system/com.apple.WindowServer
LIB=/Library/windfall-probe.dylib
SETTING=/Library/Preferences/com.apple.security.libraryvalidation.plist
die() { echo "$*" >&2; exit 1; }
server() { pgrep -x WindowServer | head -1 || true; }
root() { [ "$(id -u)" = 0 ] || die "run it with sudo"; }

# With library validation on, macOS refuses the library and the program runs without it
takes() {
    DYLD_INSERT_LIBRARIES="$HERE/windfall-probe.dylib" WINDFALL_PROBE_STDERR=1 /usr/bin/atos -help 2>&1 </dev/null | grep 'probe: loaded into atos' >/dev/null
}

settle() { killall amfid 2>/dev/null || true; sleep 2; } # it reads the setting when it starts, and launchd starts it again

forbid() {
    [ ! -f "$SETTING" ] || defaults delete "$SETTING" DisableLibraryValidation 2>/dev/null || true
    [ ! -f "$SETTING" ] || [ "$(plutil -convert json -o - "$SETTING")" != '{}' ] || rm -f "$SETTING"
    settle
}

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
    if takes; then echo "Apple's programs take the library"; else echo "Apple's programs refuse the library"; fi
    echo "window server: process $(server)"
    ;;
allow)
    root
    defaults write "$SETTING" DisableLibraryValidation -bool true
    settle
    takes || die "macOS still refuses the library; '$0 forbid' puts the setting back"
    echo "Library validation is off for the whole Mac until 'sudo $0 forbid'"
    ;;
forbid)
    root
    forbid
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
    forbid
    ;;
*) sed -n '3,14s/^# \{0,1\}//p' "$0"; exit 2 ;;
esac
