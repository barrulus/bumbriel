#!/usr/bin/env bash
set -euo pipefail
# Review workflow additions before pushing an upstream sync: jobs may trigger
# as soon as GitHub receives them, even if this validation subsequently fails.
while IFS= read -r -d '' workflow; do
  case "$workflow" in
    .github/workflows/ci.yml|.github/workflows/extended.yml|.github/workflows/release.yml) ;;
    *) echo "Unexpected workflow: $workflow; review upstream automation before pushing." >&2; exit 1 ;;
  esac
done < <(find .github/workflows -maxdepth 1 -type f \( -name '*.yml' -o -name '*.yaml' \) -print0)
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
