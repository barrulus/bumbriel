#!/usr/bin/env bash
# Wallpaper-driven palette reloads update live overview colors without closing
# the overview or resetting the carousel camera. Structural changes still close it.
set -euo pipefail
source "$UMBRIEL_HARNESS_LIB"

theme="$UMBRIEL_RUNTIME_DIR/theme.toml"
base="$UMBRIEL_RUNTIME_DIR/base.toml"
cp "$UMBRIEL_CONFIG" "$base"
cat >> "$base" <<CONFIG
[include]
files = ["$theme"]
[animation]
enabled = false
[appearance]
border_width = 8
outer_border_width = 0
corner_radius = 0
[appearance.shadow]
enabled = false
[appearance.blur]
enabled = false
[overview]
zoom = 0.5
workspace_wallpaper = false
background_blur = false
[overview.carousel]
max_elevation = 0
backdrop = false
CONFIG

write_theme() {
  cat > "$theme" <<CONFIG
[colors.overview]
workspace_background = "$1"
badge = "$1"
[[window_rule]]
match.app_id = "theme-window"
border_color_focused = "$2"
border_color_unfocused = "$2"
border_effect = "off"
CONFIG
}
shot() { "$UMBRIEL" settle; grim "$UMBRIEL_RUNTIME_DIR/$1.png"; }
blue_pixels() { "$UMBRIEL_PIXEL_PROBE" "$UMBRIEL_RUNTIME_DIR/$1.png" count 'b > 0.8 && r < 0.1 && g < 0.1'; }
green_pixels() { "$UMBRIEL_PIXEL_PROBE" "$UMBRIEL_RUNTIME_DIR/$1.png" count 'g > 0.8 && r < 0.1 && b < 0.1'; }

APP_ID=theme-window FOLLOW_CONFIGURES=1 FILL_COLOR=0xFF0000FF "$UMBRIEL_UNMAP_CLIENT" theme-window 1000 600 >/dev/null 2>&1 &
await_window theme-window
"$UMBRIEL_POINTER_CLIENT" 1280 720 move 640 360

for mode in carousel workspaces spread; do
  write_theme '#FF0000FF' '#FF0000FF'
  cp "$base" "$UMBRIEL_CONFIG"
  printf 'enabled = %s\n' "$([[ $mode == carousel ]] && echo true || echo false)" >> "$UMBRIEL_CONFIG"
  "$UMBRIEL" msg config-reload >/dev/null
  shot native
  native=$(blue_pixels native)
  if [[ $mode == spread ]]; then
    "$UMBRIEL" msg overview-open spread >/dev/null
  else
    "$UMBRIEL" msg overview-open >/dev/null
  fi
  if [[ $mode == carousel ]]; then
    "$UMBRIEL_POINTER_CLIENT" 1280 720 mod ctrl notch -1 mod none
  fi
  shot before
  before=$(blue_pixels before)
  ((before > 1000 && before < native)) || { echo "$mode did not present a scaled window"; exit 1; }
  for change in palette rule; do
    if [[ $change == palette ]]; then
      write_theme '#00FF00FF' '#FF0000FF'
    else
      write_theme '#00FF00FF' '#00FF00FF'
    fi
    "$UMBRIEL" msg config-reload >/dev/null
    shot "$mode-$change"
    after=$(blue_pixels "$mode-$change")
    ((after == before)) || { echo "$mode $change reload closed or reset overview: $before -> $after"; exit 1; }
    green=$(green_pixels "$mode-$change")
    ((green > 100)) || { echo "$mode palette stayed stale"; exit 1; }
    if [[ $change == rule ]]; then
      ((green > palette_green + 100)) || { echo "$mode rule border color stayed stale"; exit 1; }
    else
      palette_green=$green
    fi
  done
  sed -i 's/zoom = 0.5/zoom = 0.6/' "$UMBRIEL_CONFIG"
  "$UMBRIEL" msg config-reload >/dev/null
  shot structural
  (( $(blue_pixels structural) == native )) || { echo "$mode structural reload failed to close overview"; exit 1; }
done
