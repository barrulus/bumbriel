#!/usr/bin/env bash
# harness: outputs=2
# harness: xcursor-theme=true
# Shipped trail: curved path, finite fade, idle frames and output crossing.
set -euo pipefail
readonly IMAGE="$UMBRIEL_RUNTIME_DIR/trail.png"
cat >> "$UMBRIEL_CONFIG" <<TOML
[include]
files = ["$UMBRIEL_REPO/examples/effects/cursor/trail/effect.toml",
         "$UMBRIEL_REPO/examples/effects/cursor/echo/effect.toml"]
[effects]
cursor = "trail"
in_capture = true
[output."HEADLESS-1"]
position = [0, 0]
[output."HEADLESS-2"]
position = [1280, 0]
TOML
"$UMBRIEL" msg config-reload > /dev/null
"$UMBRIEL" clock-freeze > /dev/null
move() { "$UMBRIEL_POINTER_CLIENT" 2560 720 move "$1" "$2" > /dev/null; }
advance() { "$UMBRIEL" clock-advance "$1" > /dev/null; }
frames() { "$UMBRIEL" effect-frames --json | jq '[.outputs[].effect_frames] | add'; }
move 300 300
advance 40
move 400 300
advance 40
move 400 400
"$UMBRIEL" settle > /dev/null
grim -s 1 -o HEADLESS-1 "$IMAGE"
# Near the oldest sample: the curve bows off the chord midpoint before the corner.
read -r r g b < <("$UMBRIEL_PIXEL_PROBE" "$IMAGE" pixel 310 300)
(( r > 30 && g > 30 && b > 30 )) || { echo "trail did not follow previous segment: $r $g $b"; exit 1; }
read -r r g b < <("$UMBRIEL_PIXEL_PROBE" "$IMAGE" pixel 350 350)
(( r < 15 && g < 15 && b < 15 )) || { echo 'trail cut across the corner'; exit 1; }
advance 400
"$UMBRIEL" settle > /dev/null
grim -s 1 -o HEADLESS-1 "$IMAGE"
read -r r g b < <("$UMBRIEL_PIXEL_PROBE" "$IMAGE" pixel 310 300)
(( r < 15 && g < 15 && b < 15 )) || { echo 'expired trail left pixels'; exit 1; }
"$UMBRIEL" clock-resume > /dev/null
move 600 400
sleep 0.6 # real time: let the resumed motion clock expire the 300 ms tail
[[ $("$UMBRIEL" effect-frames --json | jq '[.outputs[].eligible] | add') == 0 ]] || { echo 'idle trail remained eligible'; exit 1; }
before=$(frames)
sleep 0.3 # real time: verify the idle effect schedules no further frames
[[ $(frames) == "$before" ]] || { echo 'idle trail kept requesting frames'; exit 1; }
move 800 400
move 1400 400
"$UMBRIEL" settle > /dev/null
grim -s 1 -o HEADLESS-1 "$IMAGE"
read -r r g b < <("$UMBRIEL_PIXEL_PROBE" "$IMAGE" pixel 700 400)
(( r < 15 && g < 15 && b < 15 )) || { echo 'output crossing left a tail'; exit 1; }
echo 'trail path, expiry, idle frame gating and output crossing verified'

# Compare a fresh echo with the actual themed cursor, including its hotspot.
"$UMBRIEL" clock-freeze > /dev/null
"$UMBRIEL" msg effect-cursor-set echo > /dev/null
move 300 300
"$UMBRIEL" settle > /dev/null
grim -c -s 1 -o HEADLESS-1 "$IMAGE"
advance 32
move 400 300
"$UMBRIEL" settle > /dev/null
readonly ECHO="$UMBRIEL_RUNTIME_DIR/echo.png"
grim -c -s 1 -o HEADLESS-1 "$ECHO"
read -r _ changed < <("$UMBRIEL_PIXEL_PROBE" "$IMAGE" diff "$ECHO" 16x16+292+292)
(( changed == 0 )) || { echo "cursor echo differs from the themed pointer in $changed pixels"; exit 1; }
read -r r g b < <("$UMBRIEL_PIXEL_PROBE" "$ECHO" pixel 299 299)
(( r > 240 && g > 240 && b > 240 )) || { echo 'missing themed cursor echo'; exit 1; }
advance 310
"$UMBRIEL" settle > /dev/null
grim -c -s 1 -o HEADLESS-1 "$ECHO"
read -r r g b < <("$UMBRIEL_PIXEL_PROBE" "$ECHO" pixel 299 299)
(( r < 15 && g < 15 && b < 15 )) || { echo 'expired echo left pixels'; exit 1; }
echo 'echo matches the themed cursor and fades away'
