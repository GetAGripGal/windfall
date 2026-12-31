#!/bin/bash
# SPDX-License-Identifier: MIT
# Compiles C++ sources side by side, through ccache if there is one, and links them: given all files at once, clang++
# compiles one after the other. Usage: ci/compile.sh OUT FLAGS... -- SOURCES...
set -euo pipefail
out=$1
shift
flags=()
while [ "$1" != -- ]; do flags+=("$1"); shift; done
shift
obj=$(mktemp -d)
trap 'rm -rf "$obj"' EXIT
cxx=("${CXX:-clang++}")
if command -v ccache >/dev/null; then cxx=(ccache "${cxx[@]}"); fi
most=$(getconf _NPROCESSORS_ONLN) n=0 objects=()
for source in "$@"; do
    if [ "$n" -ge "$most" ]; then wait -n; fi # a failed one ends this script
    objects+=("$obj/$((n += 1)).o")
    "${cxx[@]}" "${flags[@]}" -c "$source" -o "$obj/$n.o" &
done
while [ "$(jobs -rp | wc -l)" -gt 0 ]; do wait -n; done
for o in "${objects[@]}"; do [ -s "$o" ] || exit 1; done # one that failed before the first wait
"${CXX:-clang++}" "${flags[@]}" "${objects[@]}" -o "$out"
