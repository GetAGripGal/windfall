#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# An app's command buffer counts as scheduled only once the surface it draws into has its pixels,
# its handlers are called apart from the queue's work, and it lets go of them once they ran; one that comes later runs at once.
# A commit from the OpenGL layer waits for a window's pixels.
# With `windfall-mac draw --direct`, a drawable that the app presents itself is shown once, before its own present.
# Runs its handlers' methods, -schedule and -execute as they are in MalumAppMetal.m, with stand-ins around them (needs clang and GCC's libobjc).
set -euo pipefail
cd "$(dirname "$0")"
out="$(mktemp -d)"
trap 'rm -rf "$out"' EXIT
sed -n '/^static void app_until/,/^}/p' ../metal/MalumAppMetal.m > "$out/execute.inc"
sed -n '/^static void app_handler/,/^- (void)__waitUntilCompletedAsync/p' ../metal/MalumAppMetal.m >> "$out/execute.inc"
sed -n '/^- (void)schedule {/,/^- (void)enqueue/p' ../metal/MalumAppMetal.m | sed '$d' >> "$out/execute.inc"
sed -n '/^- (int)windowOfOpenGL {/,/^}/p; /^- (void)pixels {/,/^}/p' ../metal/MalumAppMetal.m >> "$out/execute.inc"
sed -n '/^static int app_direct/,/^static void app_hook_present/p' ../metal/MalumAppMetal.m | sed '$d; /^- (MalumAppTexture \*)toShow/,/^}/d' > "$out/direct.inc"
sed -n '/^static void app_hook_present/,/^}/p' ../metal/MalumAppMetal.m >> "$out/direct.inc"
clang -Wall -fobjc-runtime=gcc -fblocks -I"$out" -isystem "$(gcc -print-file-name=include)" test_app_present.m -o "$out/t" \
  -L"$(dirname "$(gcc -print-file-name=libobjc.so)")" -lobjc -lpthread
"$out/t"
WINDFALL_DIRECT=1 "$out/t"
