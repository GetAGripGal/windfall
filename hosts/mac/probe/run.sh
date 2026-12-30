#!/bin/bash
# Throwaway: which ways to a service a sandboxed app has. No card, no sudo.
set -eu
here=$(cd "$(dirname "$0")" && pwd); w=$(mktemp -d /tmp/wfprobe.XXXX); app=$w/Probe.app; mkdir -p "$app/Contents/MacOS"
xcrun clang -arch arm64 "$here/probe.c" -o "$app/Contents/MacOS/Probe"
cat >"$app/Contents/Info.plist" <<P
<?xml version="1.0" encoding="UTF-8"?><plist version="1.0"><dict><key>CFBundleIdentifier</key><string>org.windfall.probe</string><key>CFBundleExecutable</key><string>Probe</string><key>CFBundlePackageType</key><string>APPL</string></dict></plist>
P
cat >"$w/e.plist" <<P
<?xml version="1.0" encoding="UTF-8"?><plist version="1.0"><dict><key>com.apple.security.app-sandbox</key><true/><key>com.apple.security.temporary-exception.files.absolute-path.read-only</key><array><string>/usr/local/</string></array><key>com.apple.security.temporary-exception.files.home-relative-path.read-write</key><array><string>/.dvdcss/</string></array></dict></plist>
P
codesign -f -s - --entitlements "$w/e.plist" "$app"
"$app/Contents/MacOS/Probe" || true # makes the container
python3 "$here/server.py" "$app/Contents/MacOS/Probe" /tmp/wfprobe.sock "$HOME/.dvdcss/wfprobe.sock" "$HOME/Library/Containers/org.windfall.probe/Data/tmp/wfprobe.sock"
