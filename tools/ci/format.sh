#!/usr/bin/env bash
set -euo pipefail
mapfile -d '' files < <(find src tests umbrielfx examples/effects \( -name '*.cpp' -o -name '*.c' -o -name '*.h' -o -name '*.frag' -o -name '*.vert' -o -name '*.glsl' \) -print0)
clang-format --version
clang-format --dry-run -Werror "${files[@]}"
if grep -InE '[[:blank:]]+$' "${files[@]}"; then
  echo 'Source files contain trailing whitespace.' >&2
  exit 1
fi
just format-docs-check
just test-workflows
just check-deps
