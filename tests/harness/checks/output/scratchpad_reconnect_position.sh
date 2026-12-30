#!/usr/bin/env bash
# A scratchpad window keeps its place across a monitor reconnect when the shell's bar maps only after the output is
# back, as a shell recreating its per-output surfaces does. Each reconnect used to push it down by the bar's share.
set -euo pipefail

readonly BAR=52
readonly CYCLES=3

window_y() {
  "$UMBRIEL" windows --json | jq -r '.[] | select(.title == "pad") | .y'
}

start_bar() {
  "$UMBRIEL_LAYER_CLIENT" HEADLESS-1 "$BAR" > "$UMBRIEL_RUNTIME_DIR/bar-$1.log" 2>&1 &
  BAR_PID=$!
  for _ in $(seq 40); do
    [[ $("$UMBRIEL" outputs | awk '$1 == "HEADLESS-1" { found = 1 } found && /Usable/ { print; exit }') == *"+$BAR"* ]] \
      && return 0
    sleep 0.1
  done
  echo "bar $1 never reserved its ${BAR}px: $("$UMBRIEL" outputs | head -12)"
  return 1
}

cat >> "$UMBRIEL_CONFIG" << 'EOF'

[animation]
enabled = false

[[scratchpad]]
name = "pad"

[[window_rule]]
match.title = "^pad$"
default_scratchpad = "pad"
default_floating = true
default_floating_size_px = { width = 400, height = 300 }
default_position = { x = 440, y = 300, anchor = "top_left" }
EOF
"$UMBRIEL" msg config-reload > /dev/null

start_bar 0
foot --title=pad sh -c 'sleep 300' > /dev/null 2>&1 &
for _ in $(seq 60); do
  [[ -n $(window_y) ]] && break
  sleep 0.25
done
"$UMBRIEL" settle > /dev/null
before=$(window_y)
[[ -n $before && $before -ge $BAR ]] || { echo "SETUP FAIL: pad window at y='$before', expected below the bar"; exit 1; }

history=$before
for cycle in $(seq "$CYCLES"); do
  "$UMBRIEL" output-destroy HEADLESS-1 > /dev/null
  wait "$BAR_PID" 2> /dev/null || true
  "$UMBRIEL" output-create HEADLESS-1 > /dev/null
  "$UMBRIEL" settle > /dev/null
  start_bar "$cycle"
  "$UMBRIEL" settle > /dev/null
  history="$history -> $(window_y)"
done

after=$(window_y)
if [[ $after != "$before" ]]; then
  echo "FAIL: the scratchpad window moved across $CYCLES reconnects: y $history"
  exit 1
fi
echo "scratchpad window held y=$before across $CYCLES reconnects with the bar mapping late: $history"
