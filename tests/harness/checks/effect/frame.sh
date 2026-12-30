#!/usr/bin/env bash
# A casing fills curved cutouts on unfocused windows, clips arbitrary shader output,
# follows focus/material rules and opacity, and survives overview and close snapshots.
set -euo pipefail
source "$UMBRIEL_HARNESS_LIB"
readonly IMAGE="$UMBRIEL_RUNTIME_DIR/frame.png"
cat > "$UMBRIEL_RUNTIME_DIR/frame.glsl" <<'GLSL'
vec4 frame(vec2 uv) { return vec4(0.0, 1.0, 0.0, 1.0); }
GLSL
cat >> "$UMBRIEL_CONFIG" <<'CONFIG'
[appearance]
border_width = 8
outer_border_width = 0
corner_radius = 0
[appearance.title_bar]
mode = "off"
[appearance.shadow]
enabled = false
[appearance.blur]
enabled = false
[colors]
backdrop = "#000000FF"
[animation.windows_in]
enabled = false
[animation.windows_move]
enabled = false
[animation.windows_out]
enabled = true
style = "fade"
duration_ms = 200
curve = "linear"
[effects]
frame = "test-frame"
border_unfocused = false
[effects.preset.test-frame]
kind = "frame"
shader = "frame.glsl"
animated = false
[effects.curvature]
enabled = true
horizontal = 0.25
vertical = 0.2
duration_ms = 0
[overview]
zoom = 0.5
[[window_rule]]
match.title = "^frame-one$"
default_floating = true
default_position = { x = 100, y = 100, anchor = "top_left" }
[[window_rule]]
match.title = "^frame-two$"
default_floating = true
default_position = { x = 650, y = 100, anchor = "top_left" }
CONFIG
"$UMBRIEL" msg config-reload >/dev/null
FILL_COLOR=0xFF0000FF "$UMBRIEL_UNMAP_CLIENT" frame-one 300 200 > "$UMBRIEL_RUNTIME_DIR/one.log" 2>&1 &
await_window frame-one
FILL_COLOR=0xFF0000FF "$UMBRIEL_UNMAP_CLIENT" frame-two 300 200 > "$UMBRIEL_RUNTIME_DIR/two.log" 2>&1 &
await_window frame-two
"$UMBRIEL" settle
read -r x y w h < <(window_by_title frame-one | jq -r '[.x,.y,.w,.h] | @tsv')
id=$(window_by_title frame-one | jq -r .id)
pixel() { "$UMBRIEL_PIXEL_PROBE" "$IMAGE" pixel "$1" "$2"; }
green() {
  local r g b
  read -r r g b < <(pixel "$1" "$2")
  (( g > 230 && r < 20 && b < 20 )) || { echo "missing frame at $1,$2: $r $g $b"; exit 1; }
}
grim "$IMAGE"
window_by_title frame-one | jq -e '.active | not'
green "$((x+2))" "$((y+2))"
green "$((x+w/2))" "$((y-4))"
read -r r g b < <(pixel "$((x+w/2))" "$((y+h/2))")
(( b > 230 && g < 20 )) || { echo "frame overwrote client interior"; exit 1; }
read -r r g b < <(pixel "$((x-12))" "$((y+h/2))")
(( g < 20 )) || { echo "frame escaped its outer boundary"; exit 1; }
# The casing focuses its own window instead of falling through its curved cutout.
"$UMBRIEL_POINTER_CLIENT" 1280 720 move "$((x+2))" "$((y+2))" click 272
window_by_title frame-one | jq -e '.active'
"$UMBRIEL" settle
grim "$IMAGE"
green "$((x+2))" "$((y+2))"
# Flat windows retain the ordinary border band without covering the content.
"$UMBRIEL" msg window-toggle-curvature "$id" >/dev/null
"$UMBRIEL" settle
grim "$IMAGE"
green "$((x+w/2))" "$((y-4))"
read -r r g b < <(pixel "$((x+2))" "$((y+2))")
(( b > 230 && g < 20 )) || { echo "flat frame covered content"; exit 1; }
"$UMBRIEL" msg window-reset-curvature "$id" >/dev/null
"$UMBRIEL" msg overview-open >/dev/null
"$UMBRIEL" settle
grim "$IMAGE"
green "$((320+x/2+2))" "$((180+y/2+2))"
"$UMBRIEL" msg overview-close >/dev/null
"$UMBRIEL" settle
# The closing frame must fade together with its glass, not stay opaque.
"$UMBRIEL" clock-freeze
"$UMBRIEL" msg window-close "$id" >/dev/null
for _ in $(seq 100); do
  [[ -z $(window_by_title frame-one) ]] && break
  sleep .025
done
[[ -z $(window_by_title frame-one) ]]
"$UMBRIEL" clock-advance 100
grim "$IMAGE"
read -r r g b < <(pixel "$((x+2))" "$((y+2))")
(( g > 80 && g < 210 && r < 20 && b < 20 )) || { echo "frame did not fade with close snapshot: $r $g $b"; exit 1; }
"$UMBRIEL" clock-advance 1000
"$UMBRIEL" settle
# Uniform window opacity must not double-blend the native border underneath.
cat >> "$UMBRIEL_CONFIG" <<'CONFIG'
[[window_rule]]
match.title = "^frame-two$"
opacity = 0.5
CONFIG
"$UMBRIEL" msg config-reload >/dev/null
"$UMBRIEL" clock-advance 1000
"$UMBRIEL" settle
read -r x y w h < <(window_by_title frame-two | jq -r '[.x,.y,.w,.h] | @tsv')
grim "$IMAGE"
read -r cr cg cb < <(pixel "$((x+2))" "$((y+2))")
read -r er eg eb < <(pixel "$((x+w/2))" "$((y-4))")
(( cg > 80 && cg < 210 && eg-cg < 4 && cg-eg < 4 && er < 20 && eb < 20 )) || {
  echo "frame opacity differs over the native border: corner $cr $cg $cb, edge $er $eg $eb"; exit 1;
}
# Reloading a rule to off removes even the last static frame instance.
cat >> "$UMBRIEL_CONFIG" <<'CONFIG'
[[window_rule]]
match.title = "^frame-two$"
frame_effect = "off"
CONFIG
"$UMBRIEL" msg config-reload >/dev/null
"$UMBRIEL" clock-advance 1000
"$UMBRIEL" settle
read -r x y < <(window_by_title frame-two | jq -r '[.x,.y] | @tsv')
grim "$IMAGE"
read -r r g b < <(pixel "$((x+2))" "$((y+2))")
(( g < 20 )) || { echo "disabled frame remained visible"; exit 1; }
# Restore the material, then fullscreen must remove it even at output corners.
cat >> "$UMBRIEL_CONFIG" <<'CONFIG'
[[window_rule]]
match.title = "^frame-two$"
frame_effect = "test-frame"
opacity = 1.0
CONFIG
"$UMBRIEL" msg config-reload >/dev/null
"$UMBRIEL" clock-advance 1000
"$UMBRIEL" msg window-toggle-fullscreen >/dev/null
"$UMBRIEL" clock-advance 1000
"$UMBRIEL" settle
grim "$IMAGE"
# This fixed-size client stays centered in fullscreen; no green material may remain.
count=$("$UMBRIEL_PIXEL_PROBE" "$IMAGE" count 'g > 0.5 && r < 0.1 && b < 0.1')
(( count == 0 )) || { echo "fullscreen retained its casing"; exit 1; }
read -r r g b < <(pixel 640 360)
(( b > 230 && g < 20 )) || { echo "fullscreen lost its client"; exit 1; }
"$UMBRIEL" msg window-toggle-fullscreen >/dev/null
"$UMBRIEL" clock-advance 1000
"$UMBRIEL" settle
# Compile and draw the shipped distance-helper example at fractional scale.
cp "$UMBRIEL_REPO/examples/effects/frame/crt/shader.glsl" "$UMBRIEL_RUNTIME_DIR/frame.glsl"
cat >> "$UMBRIEL_CONFIG" <<'CONFIG'
[output."HEADLESS-1"]
scale = 1.25
CONFIG
"$UMBRIEL" msg config-reload >/dev/null
"$UMBRIEL" clock-advance 1000
"$UMBRIEL" settle
read -r x y w h < <(window_by_title frame-two | jq -r '[.x,.y,.w,.h] | @tsv')
grim -s 1 "$IMAGE"
read -r r g b < <(pixel "$((x+2))" "$((y+2))")
(( r > 15 && r < 130 && g > 15 && g < 130 && b > 15 && b < 130 )) || {
  echo "CRT material failed at fractional scale: $r $g $b"; exit 1;
}
read -r r g b < <(pixel "$((x+w/2))" "$((y+h/2))")
(( b > 230 && g < 20 )) || { echo "CRT material covered client interior"; exit 1; }
echo 'frame focus independence, clipping, pointer focus, flat border, overview, fade, opacity, overrides, fullscreen and fractional CRT material verified'
