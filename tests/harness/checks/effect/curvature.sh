#!/usr/bin/env bash
# Curvature exposes the desktop, maps real pointer events, and restores on toggle/fullscreen.
set -euo pipefail
source "$UMBRIEL_HARNESS_LIB"
readonly IMAGE="$UMBRIEL_RUNTIME_DIR/curvature.png"
readonly LOG="$UMBRIEL_RUNTIME_DIR/curved.log"
cat >> "$UMBRIEL_CONFIG" <<'CONFIG'

[appearance]
border_width = 0
outer_border_width = 0
corner_radius = 0
[appearance.title_bar]
mode = "off"
[appearance.shadow]
enabled = false
[animation.windows_in]
enabled = false
[animation.windows_out]
enabled = false
[animation.windows_move]
enabled = false
[effects.curvature]
horizontal = 0.25
vertical = 0.20
duration_ms = 180
[[window_rule]]
match.title = "^curvature-background$"
default_floating = true
default_position = { x = 220, y = 120, anchor = "top_left" }
[[window_rule]]
match.title = "^curved-probe$"
default_floating = true
default_position = { x = 240, y = 140, anchor = "top_left" }
curved = true
[[window_rule]]
match.title = "^popup-focus-regression$"
curved = true
CONFIG
"$UMBRIEL" msg config-reload >/dev/null
FILL_COLOR=0xFFFF0000 "$UMBRIEL_UNMAP_CLIENT" curvature-background 700 500 > "$UMBRIEL_RUNTIME_DIR/background.log" 2>&1 &
for _ in $(seq 100); do
  [[ $("$UMBRIEL" windows --json | jq '[.[] | select(.title == "curvature-background")] | length') == 1 ]] && break
  sleep .025
done
"$UMBRIEL" settle
LOG_POINTER_INPUT=1 "$UMBRIEL_SEAT_LOG_CLIENT" curved-probe > "$LOG" 2>&1 &
for _ in $(seq 100); do
  window=$("$UMBRIEL" windows --json | jq -c '.[] | select(.title == "curved-probe")')
  [[ -n $window ]] && break
  sleep .025
done
[[ -n $window ]]
"$UMBRIEL" settle
window=$("$UMBRIEL" windows --json | jq -c '.[] | select(.title == "curved-probe")')
id=$(jq -r .id <<< "$window")
read -r x y w h < <(jq -r '[.x,.y,.w,.h] | @tsv' <<< "$window")
jq -e '.curvature.enabled and (.curvature.horizontal == 0.25) and (.curvature.vertical == 0.2) and (.curvature.animating | not)' <<< "$window"
grim "$IMAGE"
read -r r g b < <("$UMBRIEL_PIXEL_PROBE" "$IMAGE" pixel "$((x+2))" "$((y+2))")
(( r > 200 && g < 20 && b < 20 )) || { echo "curved corner did not reveal the red window behind: $r $g $b"; exit 1; }
read -r r g b < <("$UMBRIEL_PIXEL_PROBE" "$IMAGE" pixel "$((x+w/2))" "$((y+h/2))")
(( b > 150 )) || { echo "curvature lost the window centre: $r $g $b"; exit 1; }
# A display point at (.2,.2) maps to (.173,.1784) for these strengths.
px=$((x+w/5)); py=$((y+h/5))
"$UMBRIEL_POINTER_CLIENT" 1280 720 move "$px" "$py" move "$((px+1))" "$py" click 272
await_events "$LOG" 'pointer-button code=272 state=pressed' 1
python3 - "$LOG" "$w" "$h" <<'PY'
import re, sys
text = open(sys.argv[1]).read()
w, h = map(int, sys.argv[2:])
points = re.findall(r'pointer-motion x=([\d.-]+) y=([\d.-]+)', text)
assert points, text
x, y = map(float, points[-1])
px, py = 2 * (w // 5 + 1) / w - 1, 2 * (h // 5) / h - 1
sx, sy = (px * (1 + .25 * py * py) + 1) * w / 2, (py * (1 + .2 * px * px) + 1) * h / 2
assert abs(x-sx) < 1 and abs(y-sy) < 1, (x,y,sx,sy)
PY
# Observe the transition, not just the final rule state.
"$UMBRIEL" clock-freeze
"$UMBRIEL" msg window-toggle-curvature "$id" >/dev/null
"$UMBRIEL" clock-advance 90
"$UMBRIEL" windows --json | jq -e --arg id "$id" '.[] | select(.id == $id) | .curvature | .animating and .horizontal > 0 and .horizontal < 0.25'
"$UMBRIEL" clock-advance 200
"$UMBRIEL" settle
grim "$IMAGE"
read -r r g b < <("$UMBRIEL_PIXEL_PROBE" "$IMAGE" pixel "$((x+2))" "$((y+2))")
(( b > 150 )) || { echo "toggle did not restore rectangular corner: $r $g $b"; exit 1; }
"$UMBRIEL" msg window-reset-curvature "$id" >/dev/null
"$UMBRIEL" clock-advance 90
"$UMBRIEL" windows --json | jq -e --arg id "$id" '.[] | select(.id == $id) | .curvature | .animating and .horizontal > 0'
"$UMBRIEL" msg window-focus "$id" >/dev/null
# Fullscreen entry cancels even an in-flight curve animation on the next frame,
# well before the 180 ms duration. IPC strengths describe the rendered surface.
"$UMBRIEL" msg window-toggle-fullscreen >/dev/null
"$UMBRIEL" clock-advance 1
"$UMBRIEL" windows --json | jq -e --arg id "$id" '.[] | select(.id == $id) | .curvature | (.enabled | not) and .horizontal == 0 and .vertical == 0 and (.animating | not)'
"$UMBRIEL" clock-advance 1000
"$UMBRIEL" settle
"$UMBRIEL" windows --json | jq -e --arg id "$id" '.[] | select(.id == $id) | .curvature | (.enabled | not) and .horizontal == 0'
# The toggle cannot curve a fullscreen window or change its normal preference.
"$UMBRIEL" msg window-toggle-curvature "$id" >/dev/null
"$UMBRIEL" clock-advance 200
"$UMBRIEL" settle
"$UMBRIEL" windows --json | jq -e --arg id "$id" '.[] | select(.id == $id) | .curvature | (.enabled | not) and .horizontal == 0 and .vertical == 0 and (.animating | not)'
grim "$IMAGE"
read -r r g b < <("$UMBRIEL_PIXEL_PROBE" "$IMAGE" pixel 2 2)
(( b > 150 )) || { echo "fullscreen exposed its corner: $r $g $b"; exit 1; }
"$UMBRIEL" msg window-toggle-fullscreen >/dev/null
"$UMBRIEL" clock-advance 1000
"$UMBRIEL" settle
"$UMBRIEL" windows --json | jq -e --arg id "$id" '.[] | select(.id == $id) | .curvature | .enabled and .horizontal == 0.25'
# A manually flat normal window must also stay flat after fullscreen toggles.
"$UMBRIEL" msg window-toggle-curvature "$id" >/dev/null
"$UMBRIEL" clock-advance 200
"$UMBRIEL" msg window-toggle-fullscreen >/dev/null
"$UMBRIEL" clock-advance 1000
"$UMBRIEL" settle
"$UMBRIEL" msg window-toggle-curvature "$id" >/dev/null
"$UMBRIEL" msg window-toggle-fullscreen >/dev/null
"$UMBRIEL" clock-advance 1000
"$UMBRIEL" settle
"$UMBRIEL" windows --json | jq -e --arg id "$id" '.[] | select(.id == $id) | .curvature | (.enabled | not) and .horizontal == 0 and .vertical == 0'
"$UMBRIEL" msg window-reset-curvature "$id" >/dev/null
"$UMBRIEL" clock-advance 200
"$UMBRIEL" settle
# Clicking a discarded corner must focus the red window below, not the curved one.
"$UMBRIEL_POINTER_CLIENT" 1280 720 move "$((x+2))" "$((y+2))" click 272
"$UMBRIEL" windows --json | jq -e '.[] | select(.title == "curvature-background") | .active'
"$UMBRIEL" msg window-focus "$id" >/dev/null
"$UMBRIEL" settle
# Grab a visible right edge near its curved top, away from the original edge.
read -r gx gy < <(python3 - "$x" "$y" "$w" "$h" <<'PYCODE'
import sys
x,y,w,h = map(int, sys.argv[1:])
qx,qy = 1 + 4/w, -.6
px,py = qx,qy
for _ in range(30):
    px,py = qx/(1+.25*py*py), qy/(1+.2*px*px)
print(round(x+(px+1)*w/2),round(y+(py+1)*h/2))
PYCODE
)
"$UMBRIEL_POINTER_CLIENT" 1280 720 move "$gx" "$gy" press 272 move "$((gx+40))" "$gy" release 272
"$UMBRIEL" clock-advance 250
"$UMBRIEL" settle
"$UMBRIEL" windows --json | jq -e --arg id "$id" --argjson before "$w" '.[] | select(.id == $id) | .w > $before + 20'
echo 'curved pixels, pointer coordinates, click-through, resize, animation, reset and flat fullscreen verified'


# A menu stays rectangular, but its top-left anchor follows the curved parent.
"$UMBRIEL" msg workspace-switch --index 2 >/dev/null
"$UMBRIEL" clock-advance 1000
"$UMBRIEL_POPUP_CLIENT" > "$UMBRIEL_RUNTIME_DIR/popup.log" 2>&1 &
await_events "$UMBRIEL_RUNTIME_DIR/popup.log" ready 1
"$UMBRIEL" clock-advance 1000
popup_window=$("$UMBRIEL" windows --json | jq -c '.[] | select(.title == "popup-focus-regression")')
read -r x y w h < <(jq -r '[.x,.y,.w,.h] | @tsv' <<< "$popup_window")
"$UMBRIEL_POINTER_CLIENT" 1280 720 move "$((x+w/2))" "$((y+h/2))" click 272
await_events "$UMBRIEL_RUNTIME_DIR/popup.log" popup-mapped 1
"$UMBRIEL" clock-advance 10
grim "$IMAGE"
read -r bx by bw bh < <("$UMBRIEL_PIXEL_PROBE" "$IMAGE" bbox 'r > 0.9 && g > 0.6 && g < 0.75 && b > 0.15 && b < 0.25')
python3 - "$x" "$y" "$w" "$h" "$bx" "$by" "$bw" "$bh" <<'PYCODE'
import sys
x,y,w,h,bx,by,bw,bh = map(int,sys.argv[1:])
px=py=-1.
for _ in range(30):
    px,py = -1/(1+.25*py*py), -1/(1+.2*px*px)
expected_x,expected_y = x+round((px+1)*w/2)+20,y+round((py+1)*h/2)+20
assert (bw,bh)==(120,80), (bx,by,bw,bh)
assert abs(bx-expected_x)<=2 and abs(by-expected_y)<=2, (bx,by,expected_x,expected_y)
PYCODE
echo 'flat popup retained its dimensions and followed the curved anchor'
