#!/bin/bash
# SPDX-License-Identifier: MIT
# Which parts of the checks a change needs, as PART=true or PART=false for $GITHUB_OUTPUT. Reads the changed files from
# standard input, one per line. With --all, every part. The parts are those of .github/workflows/ci.yml, which runs them
# all on master, so a dependency that is missing here shows up there.
set -euo pipefail
files=$([ "${1:-}" = --all ] || cat)
part() { # NAME PATTERN
    if [ "${all:-}" ] || grep -qE "^($2)" <<<"$files"; then echo "$1=true"; else echo "$1=false"; fi
}
if [ "${1:-}" = --all ] || grep -qE '^(\.github/workflows/ci\.yml|ci/(changed|compile|side_by_side)\.sh)$' <<<"$files"; then all=1; fi
part amd 'amdgpu/|displays/|include/|kernel/|video/|ci/[^/]*$'
part nvidia 'nvidia/|displays/|include/|kernel/|video/|amdgpu/[^/]*\.h(pp)?$|hosts/mac/accel\.hpp|ci/nvidia_sim\.sh'
part compiler 'aco/|compiler/|mesa/|include/|amdgpu/paco'
part renderer 'renderer/|radeonsi/|compiler/|mesa/|include/|amdgpu/(IOKit\.tbd|direct_frames)'
part metal 'metal/|renderer/|include/'
