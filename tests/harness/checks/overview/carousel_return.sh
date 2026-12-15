#!/usr/bin/env bash
# A clicked off-screen column returns from the exact dragged camera pose with
# a gentle start, continuous growth, and no final jump onto the real desktop.
set -euo pipefail
source "$UMBRIEL_HARNESS_LIB"
cat >> "$UMBRIEL_CONFIG" <<'CONFIG'
[output."HEADLESS-1"]
workspaces = 4
[appearance]
border_width = 0
outer_border_width = 0
corner_radius = 0
[appearance.shadow]
enabled = false
[appearance.blur]
enabled = false
[overview]
shortcuts = false
titles = false
close_buttons = false
workspace_wallpaper = false
[overview.carousel]
enabled = true
backdrop = false
CONFIG
"$UMBRIEL" msg config-reload >/dev/null
for color in red green blue yellow; do
  case $color in
    red) fill=0xFFFF0000;; green) fill=0xFF00FF00;;
    blue) fill=0xFF0000FF;; yellow) fill=0xFFFFFF00;;
  esac
  FOLLOW_CONFIGURES=1 FILL_COLOR="$fill" "$UMBRIEL_UNMAP_CLIENT" "return-$color" 1000 600 >/dev/null 2>&1 &
  await_window "return-$color"
done
blue_id=$(window_by_title return-blue | jq -r .id)
"$UMBRIEL" msg window-focus "$blue_id" >/dev/null
"$UMBRIEL" settle
grim "$UMBRIEL_RUNTIME_DIR/native.png"
bbox() { "$UMBRIEL_PIXEL_PROBE" "$UMBRIEL_RUNTIME_DIR/$1.png" bbox 'b > 0.8 && r < 0.1 && g < 0.1'; }
read -r _ ny nw nh < <(bbox native)
"$UMBRIEL" msg window-focus "$(window_by_title return-red | jq -r .id)" >/dev/null
"$UMBRIEL" settle
"$UMBRIEL" msg overview-open >/dev/null
"$UMBRIEL" settle
"$UMBRIEL_POINTER_CLIENT" 1280 720 move 640 360 press 272 move 720 280 release 272 press 273 move 760 310 release 273
"$UMBRIEL" settle
"$UMBRIEL" clock-freeze >/dev/null
grim "$UMBRIEL_RUNTIME_DIR/start.png"
read -r x y w h < <(bbox start)
"$UMBRIEL_POINTER_CLIENT" 1280 720 move "$((x + w / 2))" "$((y + h / 2))" click 272
grim "$UMBRIEL_RUNTIME_DIR/pressed.png"
read -r px py pw ph < <(bbox pressed)
(( px >= x - 2 && px <= x + 2 && py >= y - 2 && py <= y + 2 && pw >= w - 2 && pw <= w + 2 && ph >= h - 2 && ph <= h + 2 )) || { echo 'click jumped before the closing clock advanced'; exit 1; }
previous=$pw
for elapsed in $(seq 25 25 250); do
  "$UMBRIEL" clock-advance 25 >/dev/null
  grim "$UMBRIEL_RUNTIME_DIR/$elapsed.png"
  read -r _ _ width _ < <(bbox "$elapsed")
  if (( elapsed == 25 )); then
    (( width - w < (nw - w) * 15 / 100 )) || { echo "close launched too fast: $w -> $width, destination $nw"; exit 1; }
  fi
  (( width >= previous - 2 && width - previous < (nw - w) * 35 / 100 )) || { echo "close jumped or reversed at $elapsed ms: $previous -> $width"; exit 1; }
  previous=$width
done
"$UMBRIEL" clock-resume >/dev/null
"$UMBRIEL" settle
grim "$UMBRIEL_RUNTIME_DIR/finished.png"
read -r fx fy fw fh < <(bbox finished)
[[ "$fy $fw $fh" == "$ny $nw $nh" ]] || { echo 'return did not restore native window size'; exit 1; }
# The layout's existing scroll spring may finish after the camera. Its remaining
# motion must decay, rather than introducing a new jump when real trees return.
read -r last_x last_y last_w last_h < <(bbox 225)
read -r end_x end_y end_w end_h < <(bbox 250)
abs() { local value=$1; echo "$((value < 0 ? -value : value))"; }
(( $(abs "$((fx - end_x))") <= $(abs "$((end_x - last_x))") + 2 && $(abs "$((fy - end_y))") <= $(abs "$((end_y - last_y))") + 2 && fw - end_w <= end_w - last_w + 2 && fh - end_h <= end_h - last_h + 2 )) || { echo 'return jumped at the handoff to the desktop'; exit 1; }
[[ $("$UMBRIEL" windows --json | jq -r '.[] | select(.active) | .id') == "$blue_id" ]]
