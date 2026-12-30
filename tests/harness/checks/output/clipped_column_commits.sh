#!/usr/bin/env bash
# harness: outputs=2
# A column scrolled wholly past its output's edge is clipped off every output, so no output sends it frame callbacks.
# It must still commit a configure it is sent there: a gap change resizes every tiled window, and settle waits for each
# to commit, including the one hanging over the neighbour.
set -euo pipefail

spawn() {
  foot --title="$1" sh -c 'sleep 300' > /dev/null 2>&1 &
}

wait_windows() {
  for _ in $(seq 60); do
    [[ $("$UMBRIEL" windows --json | jq 'length') -eq $1 ]] && return 0
    sleep 0.25
  done
  echo "expected $1 window(s), got $("$UMBRIEL" windows --json | jq 'length')"
  return 1
}

output_x() {
  "$UMBRIEL" outputs | awk -v name="$1" '$1 == name {found = 1; next} found && /Position:/ {split($2, p, ","); print p[1]; exit}'
}

cat >> "$UMBRIEL_CONFIG" << EOF

[animation]
enabled = false
EOF
"$UMBRIEL" msg config-reload > /dev/null
for i in 1 2 3 4 5; do spawn "col-$i"; done
wait_windows 5
"$UMBRIEL" settle > /dev/null
home=$("$UMBRIEL" windows --json | jq -r '.[0].output')
edge=$(($(output_x "$home") + 1280))

# Focusing the first column scrolls the rest off the right edge, where the neighbouring output lives.
"$UMBRIEL" msg column-focus-first > /dev/null
"$UMBRIEL" settle > /dev/null

clipped=$("$UMBRIEL" windows --json | jq -r --argjson e "$edge" '[.[] | select(.x >= $e)] | sort_by(.x) | .[0].title // empty')
[[ -n $clipped ]] || {
  echo "SETUP FAIL: no column lies wholly past the shared edge at x=$edge"
  "$UMBRIEL" windows --json | jq -c '[.[] | {title, x, w}] | sort_by(.x)'
  exit 1
}
before=$("$UMBRIEL" windows --json | jq --arg t "$clipped" '.[] | select(.title == $t) | .h')
echo "$clipped lies wholly past x=$edge at height $before"

cat >> "$UMBRIEL_CONFIG" << EOF

[layout]
gap = 48
EOF
"$UMBRIEL" msg config-reload > /dev/null
if ! "$UMBRIEL" settle > /dev/null; then
  echo "FAIL: settle timed out with $clipped clipped off every output"
  exit 1
fi

after=$("$UMBRIEL" windows --json | jq --arg t "$clipped" '.[] | select(.title == $t) | .h')
if [[ $after == "$before" ]]; then
  echo "FAIL: the gap change did not resize $clipped (height stayed $before)"
  exit 1
fi
echo "$clipped committed its resize while clipped: height $before -> $after"
