#!/bin/sh
# SPDX-License-Identifier: MIT
# The Mac driver extension's own logic against a made-up card, on any computer. Usage: hosts/mac/test.sh
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I"$here/../../include" -I"$here/../../amdgpu" -I"$here/../../kernel" \
    "$here/test_accel.cpp" -o "$out/test"
"$out/test"
# macOS starts the driver only for cards of the vendors in its entitlements
for vendor in $(sed -n '/IOPCIMatch/{n;p;}' "$here/dext/Info.plist" | grep -o '0x[0-9a-f]*' | cut -c7-10 | sort -u); do
    grep -qi "0x0000$vendor&amp;0x0000FFFF" "$here/dext/driver.entitlements" || { echo "FAILED: driver.entitlements lacks vendor $vendor"; exit 1; }
    echo "entitled to vendor $vendor"
done
