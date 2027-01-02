#!/usr/bin/env bash
# harness: xcursor-theme=true
# The test theme has a white pixel one pixel up and left of the hotspot.
set -euo pipefail
readonly IMAGE="$UMBRIEL_RUNTIME_DIR/sprite.png"
cat >> "$UMBRIEL_CONFIG" <<TOML
[include]
files = ["$UMBRIEL_REPO/examples/effects/cursor/prism/effect.toml",
         "$UMBRIEL_REPO/examples/effects/cursor/duotone/effect.toml"]
[effects]
cursor = "prism"
in_capture = true
TOML
action() { "$UMBRIEL" msg "$@" > /dev/null; }
capture() {
  "$UMBRIEL" settle > /dev/null
  grim -c -s 1 -o HEADLESS-1 "$IMAGE"
}
pixel() { read -r r g b < <("$UMBRIEL_PIXEL_PROBE" "$IMAGE" pixel "$1" "$2"); }
action config-reload
"$UMBRIEL_POINTER_CLIENT" 1280 720 move 300 300 > /dev/null
capture
pixel 310 310
(( b > 180 && g > 155 && r < 175 )) || { echo "missing prism facet: $r $g $b"; exit 1; }
pixel 299 299
(( r < 100 )) || { echo 'original cursor still visible'; exit 1; }
action effect-cursor-set duotone
capture
pixel 299 299
(( r < 155 && g > 230 && b > 190 )) || { echo "cursor was not recoloured: $r $g $b"; exit 1; }
pixel 310 310
(( r < 15 && g < 15 && b < 15 )) || { echo 'previous sprite left pixels'; exit 1; }
action cursor-hide
capture
pixel 299 299
(( r < 15 && g < 15 && b < 15 )) || { echo 'hidden sprite still visible'; exit 1; }
action cursor-show
action effect-cursor-toggle
capture
pixel 299 299
(( r > 240 && g > 240 && b > 240 )) || { echo 'original cursor did not return'; exit 1; }
echo 'procedural and sampled cursors, hiding and restoration verified'

# Keep the pointer stationary over a native client surface while the compositor
# takes the resize cursor, then check that the client shape is restored.
source "$UMBRIEL_HARNESS_LIB"
action effect-cursor-set prism
"${UMBRIEL_WAYLAND_CURSOR_CLIENT:-./build-debug/tests/wayland-cursor-client}" sprite-shapes > "$UMBRIEL_RUNTIME_DIR/native.log" 2>&1 &
window=''
for _ in $(seq 80); do
  window=$("$UMBRIEL" windows --json | jq -c '.[] | select(.title == "sprite-shapes")')
  [[ -n $window ]] && break
  sleep 0.05
done
[[ -n $window ]] || { echo 'client failed to map'; exit 1; }
"$UMBRIEL" settle > /dev/null
window=$("$UMBRIEL" windows --json | jq -c '.[] | select(.title == "sprite-shapes")')
x=$(jq -r '(.x + .w - 80 | round)' <<< "$window")
y=$(jq -r '(.y + .h / 2 | round)' <<< "$window")
"$UMBRIEL_POINTER_CLIENT" 1280 720 move "$x" "$y" > /dev/null
capture
pixel "$((x + 10))" "$((y + 10))"
(( b > 180 && g > 155 )) || { echo "missing client prism: $r $g $b"; exit 1; }
pointer_hold 1280 720 mod logo -- mod none
capture
pixel "$((x - 8))" "$y"
(( b > 190 && g > 210 && r < 145 )) || { echo "missing resize handle: $r $g $b"; "$UMBRIEL" cursor-state --json; exit 1; }
pointer_release
capture
pixel "$((x - 8))" "$y"
(( r < 15 && g < 15 && b < 15 )) || { echo 'resize handle not cleared'; exit 1; }
echo 'named resize shape replaced and restored a client cursor'
