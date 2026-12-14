#!/usr/bin/env bash
# Entire scrolling layouts fit their faces, including off-screen columns. Both
# sides render, and inverse picking resolves the original off-screen window.
set -euo pipefail
source "$UMBRIEL_HARNESS_LIB"

cat >> "$UMBRIEL_CONFIG" <<'CONFIG'
[output."HEADLESS-1"]
workspaces = 4
workspace_axis = "vertical"
[animation]
enabled = false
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
max_elevation = 35
backdrop = false
CONFIG
"$UMBRIEL" msg config-reload >/dev/null

spawn() {
  FOLLOW_CONFIGURES=1 FILL_COLOR="$2" "$UMBRIEL_UNMAP_CLIENT" "$1" 1000 600 >/dev/null 2>&1 &
  await_window "$1"
}
pointer() { "$UMBRIEL_POINTER_CLIENT" 1280 720 "$@"; }
shot() { "$UMBRIEL" settle; grim "$UMBRIEL_RUNTIME_DIR/$1.png"; }
count() { "$UMBRIEL_PIXEL_PROBE" "$UMBRIEL_RUNTIME_DIR/$1.png" count "$2"; }
red='r > 0.8 && g < 0.1 && b < 0.1'
green='g > 0.8 && r < 0.1 && b < 0.1'
blue='b > 0.8 && r < 0.1 && g < 0.1'
yellow='r > 0.8 && g > 0.8 && b < 0.1'
magenta='r > 0.8 && b > 0.8 && g < 0.1'

spawn extent-red 0xFFFF0000
spawn extent-green 0xFF00FF00
spawn extent-blue 0xFF0000FF
spawn extent-yellow 0xFFFFFF00
"$UMBRIEL" msg window-focus "$(window_by_title extent-red | jq -r .id)" >/dev/null
pointer move 640 360
"$UMBRIEL" msg overview-open >/dev/null
shot wide
for color in "$red" "$green" "$blue" "$yellow"; do
  (( $(count wide "$color") > 500 )) || { echo "carousel cropped a scrolling column: $color"; exit 1; }
done
red_before=$(count wide "$red")
read -r _ _ _ height < <("$UMBRIEL_PIXEL_PROBE" "$UMBRIEL_RUNTIME_DIR/wide.png" bbox "$green")
pointer mod ctrl notch -1 notch -1 notch -1 notch -1 notch -1 notch -1 mod none
shot zoomed
read -r _ _ _ zoomed_height < <("$UMBRIEL_PIXEL_PROBE" "$UMBRIEL_RUNTIME_DIR/zoomed.png" bbox "$green")
(( zoomed_height > height * 19 / 10 )) || { echo "zoom clipped the face vertically: $height -> $zoomed_height"; exit 1; }
# Re-entry restores exactly the resting camera.
"$UMBRIEL" msg overview-close >/dev/null
"$UMBRIEL" msg overview-open >/dev/null
shot wide
read -r x y w h < <("$UMBRIEL_PIXEL_PROBE" "$UMBRIEL_RUNTIME_DIR/wide.png" bbox "$blue")
pointer move "$((x + w / 2))" "$((y + h / 2))" click 272
"$UMBRIEL" settle
[[ $("$UMBRIEL" windows --json | jq -r '.[] | select(.active) | .title') == extent-blue ]] || { echo 'off-screen column picking selected the wrong window'; exit 1; }

"$UMBRIEL" msg overview-open >/dev/null
"$UMBRIEL" msg window-close "$(window_by_title extent-blue | jq -r .id)" >/dev/null
await_window_closed extent-blue
shot removed
(( $(count removed "$blue") == 0 )) || { echo 'removed column left stale face content'; exit 1; }
(( $(count removed "$red") > red_before )) || { echo 'workspace face did not refit after removing a column'; exit 1; }

"$UMBRIEL" msg overview-close >/dev/null
"$UMBRIEL" msg workspace-switch --index 3 >/dev/null
spawn extent-back 0xFFFF00FF
"$UMBRIEL" msg workspace-switch --index 1 >/dev/null
pointer move 640 360
"$UMBRIEL" msg overview-open >/dev/null
shot level
(( $(count level "$magenta") == 0 )) || { echo 'rear face drew through the opaque front'; exit 1; }
pointer move 640 360 press 272 move 640 0 release 272
shot elevated
(( $(count elevated "$magenta") > 50 )) || { echo 'exposed reverse side of the rear face was culled'; exit 1; }

# The workspace axis changes the scrolling layout to vertical columns.
sed -i 's/workspace_axis = "vertical"/workspace_axis = "horizontal"/' "$UMBRIEL_CONFIG"
"$UMBRIEL" msg config-reload >/dev/null
pointer move 640 360
"$UMBRIEL" msg overview-open >/dev/null
shot tall
for color in "$red" "$green" "$yellow"; do
  (( $(count tall "$color") > 500 )) || { echo "carousel cropped a vertical column: $color"; exit 1; }
done
read -r _ _ width _ < <("$UMBRIEL_PIXEL_PROBE" "$UMBRIEL_RUNTIME_DIR/tall.png" bbox "$green")
pointer mod ctrl notch -1 notch -1 notch -1 notch -1 notch -1 notch -1 mod none
shot tall-zoomed
read -r _ _ zoomed_width _ < <("$UMBRIEL_PIXEL_PROBE" "$UMBRIEL_RUNTIME_DIR/tall-zoomed.png" bbox "$green")
(( zoomed_width > width * 19 / 10 )) || { echo "zoom clipped the tall face horizontally: $width -> $zoomed_width"; exit 1; }
