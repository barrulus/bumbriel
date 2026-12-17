#!/usr/bin/env bash
# A window that opens into a shown scratchpad fades in on the scratchpad animation's clock, not windows_in's, and still
# fades in when windows_in is off.
set -euo pipefail

readonly CLIENT="${UMBRIEL_POPUP_CLIENT:-./build-debug/tests/popup-client}"
BASELINE="$(< "$UMBRIEL_CONFIG")"
readonly BASELINE

sample_blue() {
  "$UMBRIEL_PIXEL_PROBE" "$1" mean 20x20+630+350 | awk '{ print $3 }'
}

window_count() {
  "$UMBRIEL" windows --json | jq 'length'
}

# Opens the client into scratchpad $1 while it shows, then samples the window 300 ms and 3000 ms into its fade.
open_into() {
  local pad=$1 log="$UMBRIEL_RUNTIME_DIR/$1-client.log"
  "$UMBRIEL" msg scratchpad-toggle "$pad" > /dev/null
  "$CLIENT" > "$log" 2>&1 &
  CLIENT_PID=$!
  for _ in $(seq 60); do
    rg -q '^ready$' "$log" && break
    sleep 0.1
  done
  if ! rg -q '^ready$' "$log"; then
    echo "client for $pad never became ready: $(cat "$log")"
    exit 1
  fi
  "$UMBRIEL" clock-advance 300
  grim "$UMBRIEL_RUNTIME_DIR/$pad-early.png"
  EARLY=$(sample_blue "$UMBRIEL_RUNTIME_DIR/$pad-early.png")
  "$UMBRIEL" clock-advance 2700
  grim "$UMBRIEL_RUNTIME_DIR/$pad-late.png"
  LATE=$(sample_blue "$UMBRIEL_RUNTIME_DIR/$pad-late.png")
  if (( LATE < 80 )); then
    echo "window opened into $pad was not visible once every fade had finished: blue=$LATE"
    exit 1
  fi
}

close_client() {
  kill "$CLIENT_PID"
  for _ in $(seq 40); do
    [[ $(window_count) == 0 ]] && break
    "$UMBRIEL" clock-advance 1000
    sleep 0.1
  done
}

write_config() {
  printf '%s\n' "$BASELINE" > "$UMBRIEL_CONFIG"
  cat >> "$UMBRIEL_CONFIG"
  "$UMBRIEL" msg config-reload > /dev/null
}

common='
[colors]
backdrop = "#000000FF"

[appearance]
border_width = 0
outer_border_width = 0
corner_radius = 0

[[scratchpad]]
name = "slow-open"

[[scratchpad]]
name = "no-open"
'

"$UMBRIEL" clock-freeze

# A long windows_in and a short scratchpad fade: the window must be fully shown well before windows_in would end.
write_config << EOF
$common
[animation.windows_in]
enabled = true
duration_ms = 2000
curve = "linear"

[animation.scratchpad]
enabled = true
duration_ms = 200
curve = "linear"
dim = 0.0
blur = false

[[window_rule]]
match.title = "^popup-focus-regression$"
default_scratchpad = "slow-open"
EOF
open_into slow-open
if (( EARLY * 10 < LATE * 9 )); then
  echo "scratchpad window followed windows_in's 2000 ms instead of the scratchpad's 200 ms: blue $EARLY of $LATE at 300 ms"
  exit 1
fi
first="$EARLY/$LATE"
close_client

# windows_in off and a long scratchpad fade: the window must still be fading in at 300 ms.
write_config << EOF
$common
[animation.windows_in]
enabled = false

[animation.scratchpad]
enabled = true
duration_ms = 2000
curve = "linear"
dim = 0.0
blur = false

[[window_rule]]
match.title = "^popup-focus-regression$"
default_scratchpad = "no-open"
EOF
open_into no-open
if (( EARLY * 10 > LATE * 6 )); then
  echo "scratchpad window snapped in with windows_in off instead of fading over 2000 ms: blue $EARLY of $LATE at 300 ms"
  exit 1
fi

echo "windows opening into a shown scratchpad faded on its clock: blue at 300 ms $first (200 ms pad), $EARLY/$LATE (2000 ms pad)"
