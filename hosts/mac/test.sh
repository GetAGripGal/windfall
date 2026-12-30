#!/bin/sh
# SPDX-License-Identifier: MIT
# The Mac driver extension's own logic against a made-up card, on any computer. Usage: hosts/mac/test.sh
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I"$here/../../include" -I"$here/../../amdgpu" -I"$here/../../kernel" \
    "$here/test_accel.cpp" -o "$out/test"
for check in address,undefined thread; do
    ${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=$check -pthread "$here/test_keeper.cpp" -o "$out/keeper"
    "$out/keeper"
done
"$out/test"
# Each card that the driver has a name for is one that macOS gives it
for device in $(sed -n '/^const char \*model/,/^}/s/.*case 0x\([0-9a-f]*\):.*/\1/p' "$here/dext/WindfallDriver.cpp"); do
    sed -n '/IOPCIMatch/{n;p;}' "$here/dext/Info.plist" | grep -q "0x$device" || { echo "FAILED: Info.plist lacks card $device"; exit 1; }
done
# macOS starts the driver only for cards of the vendors in its entitlements
for vendor in $(sed -n '/IOPCIMatch/{n;p;}' "$here/dext/Info.plist" | grep -o '0x[0-9a-f]*' | cut -c7-10 | sort -u); do
    grep -qi "0x0000$vendor&amp;0x0000FFFF" "$here/dext/driver.entitlements" || { echo "FAILED: driver.entitlements lacks vendor $vendor"; exit 1; }
    echo "entitled to vendor $vendor"
done
