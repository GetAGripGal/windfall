#!/bin/sh
# SPDX-License-Identifier: MIT
# Usage: hosts/mac/build_keeper.sh OUTPUT. Needs the Command Line Tools
set -eu
here=$(cd "$(dirname "$0")" && pwd)
xcrun clang++ -arch arm64 -mmacosx-version-min=26.0 -std=c++20 -O2 -Wall -Wextra -Werror -I"$here/../../include" \
    -framework IOKit -framework CoreFoundation "$here/keeper.cpp" -o "$1"
