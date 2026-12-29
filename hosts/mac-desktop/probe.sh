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
LIB=/Library/windfall-probe.dylib
# shellcheck source=common.sh
source "$HERE/common.sh"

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
    allow
    ;;
forbid)
    root
    forbid
    ;;
once)
    may_restart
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
