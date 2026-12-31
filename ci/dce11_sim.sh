#!/bin/sh
# SPDX-License-Identifier: MIT
# Builds and runs dce11_sim: showing frames on a Polaris card, against a simulated display engine. No hardware needed.
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "$root/build"
${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I"$root/amdgpu" -I"$root/include" \
    "$root/amdgpu/dce11_sim.cpp" -o "$root/build/dce11_sim"
"$root/build/dce11_sim"
