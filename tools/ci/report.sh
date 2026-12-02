#!/usr/bin/env bash
set -euo pipefail
mode=${1:-debug}
mkdir -p ci-results
# Runtime directories contain sockets and FIFOs. Archive only diagnostic files.
shopt -s nullglob
runtime_dirs=(/tmp/umv.*)
: > ci-results/harness-files.list
if ((${#runtime_dirs[@]})); then
  find "${runtime_dirs[@]}" -maxdepth 1 -type f -print0 > ci-results/harness-files.list
fi
if [[ -s ci-results/harness-files.list ]]; then
  tar --null --files-from=ci-results/harness-files.list -czf ci-results/harness-failures.tar.gz
fi
python3 - "$mode" <<'PY'
import json
import os
import pathlib
import sys
path = pathlib.Path(f'build-{sys.argv[1]}/meson-logs/testlog.json')
lines = ['### Test capabilities and results', '']
nodes = list(pathlib.Path('/dev/dri').glob('renderD*'))
lines.append('DRM render nodes: ' + (', '.join(map(str, nodes)) or 'none; hardware coverage is unavailable'))
if path.exists():
    tests = [json.loads(line) for line in path.read_text().splitlines() if line.strip()]
    counts = {}
    for test in tests:
        result = test['result']
        counts[result] = counts.get(result, 0) + 1
    lines.extend(['', ', '.join(f'{result}: {count}' for result, count in sorted(counts.items()))])
    for test in tests:
        if test['result'] != 'OK':
            lines.append(f"- {test['result']}: {test['name']}")
else:
    lines.extend(['', 'No Meson test report was produced; inspect the build log.'])
text = '\n'.join(lines) + '\n'
print(text)
if os.environ.get('GITHUB_STEP_SUMMARY'):
    with open(os.environ['GITHUB_STEP_SUMMARY'], 'a') as summary:
        summary.write(text)
PY
