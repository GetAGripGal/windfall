#!/bin/bash
# SPDX-License-Identifier: MIT
# Runs commands at the same time and prints the output of each once it ends. Fails if one of them does.
# Usage: ci/side_by_side.sh COMMAND...   (each one argument, for sh -c)
set -uo pipefail
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
pids=()
for command in "$@"; do
    sh -c "$command" >"$out/${#pids[@]}" 2>&1 &
    pids+=($!)
done
rc=0
for i in "${!pids[@]}"; do
    n=$((i + 1))
    if wait "${pids[$i]}"; then result=passed; else result=FAILED rc=1; fi
    echo "::group::${!n}: $result"
    cat "$out/$i"
    echo "::endgroup::"
    [ $result = passed ] || echo "::error::failed: ${!n}"
done
exit $rc
