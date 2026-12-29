#!/bin/bash
# SPDX-License-Identifier: MIT
# The card draws this Mac's whole desktop until the window server's next start (issue 319). A trial: NOT RUN YET.
# Needs SIP off, a card that is started (windfall-mac start) and no monitor on the Mac's own ports. An Nvidia card only, so far.
# Run it over SSH from another computer: `on` and `off` log the user out, and unsaved work in open apps is lost.
#   sudo --preserve-env=SSH_CONNECTION ./desktop.sh on PACKAGE   PACKAGE: the folder with windfall-mac, malum_gpud-nvidia
#   sudo --preserve-env=SSH_CONNECTION ./desktop.sh off          the Mac's own GPU draws again, and every setting is put back
#   ./desktop.sh status
#   ./desktop.sh log
# The way back without `off`: the library is there for one start. If the window server ends for any reason, the next one draws on the
# Mac's own GPU. Run `off` then, too, before `windfall-mac stop`.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
# shellcheck source=common.sh
source "$HERE/common.sh"
ROOT=/usr/local/windfall-desktop
LABEL=org.windfall.desktop-trial
LIB=$ROOT/windfall-desktop.dylib
BUNDLE=/Library/GPUBundles/AddonDesktop.bundle # these two: include/addon_slot.h, renderer/metal/windfall_desktop.h
FLAG=/Library/GPUBundles/windfall-desktop.on
GLOBAL=/Library/Preferences/.GlobalPreferences
LOG=/var/log/windfall-desktop-trial.log

stop_renderer() {
    launchctl bootout "system/$LABEL" 2>/dev/null || true
    for _ in $(seq 10); do launchctl print "system/$LABEL" >/dev/null 2>&1 || break; sleep 1; done
    rm -f /private/tmp/malum-gpu.*
}

clean() { # the window server doesn't use any of it now
    stop_renderer
    rm -f "$FLAG" /private/tmp/windfall-ws-starts
    defaults delete "$GLOBAL" CAEnableIOSurfaceCompression 2>/dev/null || true
    rm -rf "${BUNDLE:?}" "${ROOT:?}"
    forbid
}

start_renderer() { # as the window server's own account: it needs no root, and both write the shared files
    local q=/System/Library/Frameworks/QuartzCore.framework/Versions/A/Resources/default.metallib
    local s=/System/Library/PrivateFrameworks/SkyLight.framework/Versions/A/Resources/SkyLightShaders.air64.metallib
    local m=/System/Library/Frameworks/MetalPerformanceShaders.framework/Versions/A/Frameworks/MPSImage.framework/Versions/A/Resources/default.metallib f
    for f in "$q" "$s" "$m"; do [ -f "$f" ] || die "$f isn't there: this macOS keeps its shaders elsewhere"; done
    rm -f /private/tmp/malum-gpu.*
    : >"$LOG"
    chown _windowserver "$LOG"
    launchctl submit -l "$LABEL" -o "$LOG" -e "$LOG" -- /usr/bin/sudo -n -u _windowserver /usr/bin/env RWA_ZINK=any HOME="$ROOT/cache" \
        MESA_SHADER_CACHE_DIR="$ROOT/cache" "$ROOT/malum_gpud" "$q" "$ROOT/cache/pipelines.bin" "$s" "$m"
    for _ in $(seq 60); do
        if [ -e /private/tmp/malum-gpu.ready ]; then return; fi
        sleep 1
    done
    tail -n 20 "$LOG" >&2
    return 1
}

case "${1:-}" in
on)
    may_restart
    package=$(cd "${2:?the folder with windfall-mac}" && pwd)
    [ ! -e "$ROOT" ] || die "$ROOT is there already: '$0 off' first"
    ! defaults read "$GLOBAL" CAEnableIOSurfaceCompression >/dev/null 2>&1 || die "CAEnableIOSurfaceCompression is set already, and not by this script"
    [ ! -e "$BUNDLE" ] || die "$BUNDLE is there already, and not from this script"
    for f in malum_gpud-nvidia windfall-nvidia; do [ -x "$package/$f" ] || die "$package/$f is missing"; done
    for f in windfall-desktop.dylib AddonDesktop.bundle; do [ -e "$HERE/$f" ] || die "$HERE/$f is missing"; done
    pgrep -f 'windfall-nvidia serve' >/dev/null || die "the card isn't running: $package/windfall-mac start"
    trap 'echo "failed: putting everything back" >&2; clean' EXIT
    mkdir -p "$ROOT/cache" /Library/GPUBundles
    install -o root -g wheel -m 755 "$package/malum_gpud-nvidia" "$ROOT/malum_gpud"
    install -o root -g wheel -m 755 "$HERE/windfall-desktop.dylib" "$LIB"
    chown _windowserver "$ROOT/cache"
    cp -R "$HERE/AddonDesktop.bundle" "$BUNDLE"
    chown -R root:wheel "$BUNDLE"
    start_renderer
    allow
    defaults write "$GLOBAL" CAEnableIOSurfaceCompression -bool false # apps' windows; the window server's own are the library's
    touch "$FLAG"
    chmod 644 "$FLAG"
    launchctl debug "$SERVICE" --environment "DYLD_INSERT_LIBRARIES=$LIB"
    trap - EXIT # from here on `off` is the way back
    restart
    sleep 5
    "$0" status
    ;;
off)
    may_restart
    [ -e "$ROOT" ] || die "it isn't on"
    rm -f "$FLAG"
    restart
    clean
    echo "The Mac's own GPU draws the desktop, and library validation is on again"
    ;;
status)
    echo "window server: process $(server)"
    [ -e "$ROOT" ] && echo "renderer: $(pgrep -f "$ROOT/malum_gpud" | tr '\n' ' ')" || echo "off"
    log show --last 10m --info --style compact --predicate 'subsystem == "org.windfall.desktop"' | grep "WindowServer\[$(server):" | tail -5 || true
    ;;
log)
    tail -n 60 "$LOG" 2>/dev/null || true
    log show --last "${2:-10m}" --info --style compact \
        --predicate 'subsystem == "org.windfall.desktop" OR (process == "WindowServer" AND (eventMessage CONTAINS "RAVYN-MTL" OR eventMessage CONTAINS "windfall"))' | tail -n 100
    ;;
*) sed -n '3,12s/^# \{0,1\}//p' "$0"; exit 2 ;;
esac
