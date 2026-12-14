#!/usr/bin/env bash
# Live carousel projection, wrapped navigation, tilt, zoom, picking, and return
# to native presentation. Pixel assertions distinguish the carousel from a flat
# overview and a workspace switch that accidentally closed it.
set -euo pipefail
source "$UMBRIEL_HARNESS_LIB"

cat >> "$UMBRIEL_CONFIG" <<'CONFIG'
[output."HEADLESS-1"]
workspaces = 4
[animation]
curve = "linear"
[animation.overview]
duration_ms = 200
workspace_curve = "linear"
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
scale = 0.65
max_elevation = 35
backdrop = true
CONFIG
"$UMBRIEL" msg config-reload >/dev/null

pointer() { "$UMBRIEL_POINTER_CLIENT" 1280 720 "$@"; }
shot() { "$UMBRIEL" settle; grim "$UMBRIEL_RUNTIME_DIR/$1.png"; }
red_pixels() { "$UMBRIEL_PIXEL_PROBE" "$UMBRIEL_RUNTIME_DIR/$1.png" count 'r > 0.8 && g < 0.1 && b < 0.1'; }

mkfifo "$UMBRIEL_RUNTIME_DIR/red-input"
exec {red_fd}<>"$UMBRIEL_RUNTIME_DIR/red-input"
REPAINT_ON_STDIN=1 FOLLOW_CONFIGURES=1 FILL_COLOR=0xFFFF0000 "$UMBRIEL_UNMAP_CLIENT" carousel-red 1000 600 <&"$red_fd" >"$UMBRIEL_RUNTIME_DIR/red.log" 2>&1 &
await_window carousel-red
red_id=$(window_by_title carousel-red | jq -r .id)
"$UMBRIEL" msg workspace-switch --index 2 >/dev/null
FOLLOW_CONFIGURES=1 FILL_COLOR=0xFF00FF00 "$UMBRIEL_UNMAP_CLIENT" carousel-green 1000 600 >"$UMBRIEL_RUNTIME_DIR/green.log" 2>&1 &
await_window carousel-green
"$UMBRIEL" msg workspace-switch --index 1 >/dev/null
pointer move 640 360
shot native
"$UMBRIEL" msg overview-open >/dev/null
shot open
native=$(red_pixels native)
opened=$(red_pixels open)
((opened > native / 3 && opened < native / 2)) || { echo "carousel scale incorrect: native=$native overview=$opened"; exit 1; }

# Pointer elevation must alter the face's projected area. Returning to centre
# must restore it, with no accumulating camera drift.
pointer move 640 40
shot tilted
tilted=$(red_pixels tilted)
((tilted < opened * 99 / 100)) || { echo "pointer did not tilt the face: $opened -> $tilted"; exit 1; }
pointer move 640 360
shot centred
centred=$(red_pixels centred)
((centred == opened)) || { echo "camera did not return to centre: $opened -> $centred"; exit 1; }

pointer_hold 1280 720 mod ctrl notch -1 -- mod none
shot zoomed
zoomed=$(red_pixels zoomed)
((zoomed > opened * 115 / 100)) || { echo "Ctrl-scroll did not zoom: $opened -> $zoomed"; exit 1; }
pointer_release

# Ordinary wheel navigation wraps regardless of the workspace cyclic setting.
pointer notch -1
"$UMBRIEL" settle
[[ $("$UMBRIEL_WORKSPACE_CLIENT") == 4 ]] || { echo "carousel failed to wrap backwards"; exit 1; }
pointer notch 1
shot wrapped
[[ $("$UMBRIEL_WORKSPACE_CLIENT") == 1 ]] || { echo "carousel failed to wrap forwards"; exit 1; }
(( $(red_pixels wrapped) > opened )) || { echo "wrapped workspace lost its live face or zoom"; exit 1; }

# Finger scroll follows either physical axis without selecting until release.
# Losing the device cancels instead of committing its unfinished rotation.
pointer axis horizontal -210
"$UMBRIEL" settle
[[ $("$UMBRIEL_WORKSPACE_CLIENT") == 1 ]] || { echo "device loss committed carousel navigation"; exit 1; }
pointer_hold 1280 720 axis horizontal -210 -- axis-stop horizontal
[[ $("$UMBRIEL_WORKSPACE_CLIENT") == 1 ]] || { echo "finger motion committed before release"; exit 1; }
pointer_release
"$UMBRIEL" settle
[[ $("$UMBRIEL_WORKSPACE_CLIENT") == 4 ]] || { echo "finger scroll failed to wrap"; exit 1; }
pointer notch 1
"$UMBRIEL" settle

# At half a turn step both adjacent faces must be visible together.
"$UMBRIEL" clock-freeze >/dev/null
pointer notch 1
"$UMBRIEL" clock-advance 100 >/dev/null
grim "$UMBRIEL_RUNTIME_DIR/turn.png"
red=$(red_pixels turn)
green=$("$UMBRIEL_PIXEL_PROBE" "$UMBRIEL_RUNTIME_DIR/turn.png" count 'g > 0.7 && r < 0.1 && b < 0.1')
((red > 1000 && green > 1000)) || { echo "rotation did not show adjacent live faces: red=$red green=$green"; exit 1; }
"$UMBRIEL" clock-advance 300 >/dev/null
"$UMBRIEL" clock-resume >/dev/null

# Clicking the backdrop cannot accept the workspace. A face click does accept
# and focuses the window, restoring its full native presentation.
pointer move 10 360 click 272
shot background-click
green=$("$UMBRIEL_PIXEL_PROBE" "$UMBRIEL_RUNTIME_DIR/background-click.png" count 'g > 0.7 && r < 0.1 && b < 0.1')
((green > 1000 && green < native * 3 / 4)) || { echo "backdrop click selected or lost the workspace"; exit 1; }
pointer move 640 360 click 272
shot selected
[[ $("$UMBRIEL" windows --json | jq -r '.[] | select(.active) | .title') == carousel-green ]] || { echo "face click failed to focus its window: $("$UMBRIEL" windows --json)"; exit 1; }
green=$("$UMBRIEL_PIXEL_PROBE" "$UMBRIEL_RUNTIME_DIR/selected.png" count 'g > 0.7 && r < 0.1 && b < 0.1')
((green > native * 9 / 10)) || { echo "face did not return to native size"; exit 1; }

# Re-entry resets zoom. Removing a mirrored window while open must not leave a
# stale face or press target, and the flat spread remains separately available.
"$UMBRIEL" msg workspace-switch --index 1 >/dev/null
"$UMBRIEL" msg overview-open >/dev/null
shot reopened
(( $(red_pixels reopened) == opened )) || { echo "zoom leaked across overview entries"; exit 1; }
"$UMBRIEL" renderer-recover >/dev/null
await_lines "$UMBRIEL_LOG" '.*renderer recreated' 1 0.02
# Renderer replacement invalidates client textures. Ask for fresh content,
# verifying that frame callbacks and the new face program still present it.
echo R >&"$red_fd"
await_lines "$UMBRIEL_RUNTIME_DIR/red.log" repainted 1
shot recovered
(( $(red_pixels recovered) == opened )) || { echo "renderer recovery lost the carousel projection"; exit 1; }
"$UMBRIEL" msg window-close "$red_id" >/dev/null
await_window_closed carousel-red
shot unmapped
(( $(red_pixels unmapped) == 0 )) || { echo "unmapped window left a stale carousel image"; exit 1; }
"$UMBRIEL" msg overview-open spread >/dev/null
"$UMBRIEL" settle

# A dynamic inventory prunes an empty row under the open carousel. The surviving
# window moves to a different ordinal but must retain its live face and picking.
sed -i 's/workspaces = 4/workspaces = "dynamic"/' "$UMBRIEL_CONFIG"
"$UMBRIEL" msg config-reload >/dev/null
"$UMBRIEL" msg overview-open >/dev/null
"$UMBRIEL" msg window-focus "$(window_by_title carousel-green | jq -r .id)" >/dev/null
"$UMBRIEL" settle
pointer move 640 360 click 272
"$UMBRIEL" settle
[[ $("$UMBRIEL" windows --json | jq -r '.[] | select(.active) | .title') == carousel-green ]] || { echo "dynamic inventory lost its surviving window"; exit 1; }

# An explicit modifier-wheel binding wins over the carousel's camera control.
cat >> "$UMBRIEL_CONFIG" <<'CONFIG'
[keybinds]
"Ctrl+WheelDown" = "workspace-next"
CONFIG
"$UMBRIEL" msg config-reload >/dev/null
"$UMBRIEL" msg overview-open >/dev/null
"$UMBRIEL" settle
pointer mod ctrl notch 1 mod none
"$UMBRIEL" settle
[[ $("$UMBRIEL_WORKSPACE_CLIENT") == 2 ]] || { echo "carousel zoom swallowed an explicit Ctrl-wheel binding"; exit 1; }
