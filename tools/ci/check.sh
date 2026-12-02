#!/usr/bin/env bash
# Run inside nix develop. The same build serves unit and compositor checks.
set -euo pipefail
# Mesa's software flag alone still lets the compositor try to open a DRM node.
export WLR_RENDERER_FORCE_SOFTWARE=1
export LIBGL_ALWAYS_SOFTWARE=1
export __EGL_VENDOR_LIBRARY_FILENAMES="${UMBRIEL_CI_EGL_VENDOR:?Run this script inside nix develop}"
mode=${1:-debug}
coverage=${2:-smoke}
case "$mode" in debug|asan) ;; *) echo "Unknown build mode: $mode" >&2; exit 2 ;; esac
case "$coverage" in smoke|full) ;; *) echo "Unknown coverage: $coverage" >&2; exit 2 ;; esac
mkdir -p ci-results
status=0
# Preserve an independent harness result even if a unit test fails.
just test "$mode" 2>&1 | tee ci-results/unit.log || status=1
if [[ $coverage == full ]]; then
  filters=()
else
  filters=(layout/ focus/ fullscreen effect/frame effect/curvature effect/reload)
fi
just mode="$mode" check "${filters[@]}" -j 2 2>&1 | tee ci-results/harness.log || status=1
exit "$status"
