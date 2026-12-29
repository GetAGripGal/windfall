# SPDX-License-Identifier: MIT
# shellcheck shell=bash
# What probe.sh and desktop.sh share. HERE is their folder, with windfall-probe.dylib.
SERVICE=system/com.apple.WindowServer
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
    die "the window server didn't come back in 60 seconds: the script's way back, then 'sudo shutdown -r now'"
}

allow() {
    defaults write "$SETTING" DisableLibraryValidation -bool true
    settle
    takes || die "macOS still refuses the library; 'sudo $HERE/probe.sh forbid' puts the setting back"
    echo "Library validation is off for the whole Mac until 'sudo $HERE/probe.sh forbid'"
}

may_restart() {
    root
    csrutil status | grep -q 'status: disabled' || die "System Integrity Protection is on: macOS would ignore the library"
    [ -n "${SSH_CONNECTION:-}${WINDFALL_NO_SSH:-}" ] || die "run it over SSH: this ends the desktop's session (sudo --preserve-env=SSH_CONNECTION)"
}
