#!/usr/bin/env bash
# harness: xcursor-theme=true
# The SVG cursor backend renders a theme directory of static SVGs through
# librsvg. The buffer is supersampled and keeps the viewBox aspect ratio, and a
# name the theme does not provide falls back to the Xcursor manager.
set -euo pipefail
source "$UMBRIEL_HARNESS_LIB"

THEME=$UMBRIEL_RUNTIME_DIR/svg-cursors
SCALABLE=$UMBRIEL_RUNTIME_DIR/scalable-cursors
EMPTY=$UMBRIEL_RUNTIME_DIR/empty-cursors
POINTER=${UMBRIEL_POINTER_CLIENT:-./build-debug/tests/pointer-client}
mkdir -p "$THEME" "$SCALABLE/cursors_scalable/left_ptr" "$EMPTY"

cat > "$THEME/theme.toml" <<'EOF'
[theme]
hotspot_x = 0.5
hotspot_y = 0.5

[cursor.default]
hotspot_x = 0.25
hotspot_y = 0.75
frames = ["default/f0.svg", "default/f1.svg"]
delays = [60, 60]
EOF

# 48x24 viewBox: twice as wide as tall, supersampled 4x into a 192x96 buffer.
cat > "$THEME/default.svg" <<'EOF'
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 48 24" width="48" height="24">
  <rect x="1" y="1" width="46" height="22" rx="4" fill="#112233" stroke="#ffffff" stroke-width="2"/>
</svg>
EOF

mkdir -p "$THEME/default"
# Frame 1 is portrait: the animation swaps to a 48x96 texture at 4x.
cat > "$THEME/default/f0.svg" <<'EOF'
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 48 24" width="48" height="24">
  <rect x="1" y="1" width="46" height="22" rx="4" fill="#112233" stroke="#ffffff" stroke-width="2"/>
</svg>
EOF
cat > "$THEME/default/f1.svg" <<'EOF'
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 48" width="24" height="48">
  <rect x="1" y="1" width="22" height="46" rx="4" fill="#332211" stroke="#ffffff" stroke-width="2"/>
</svg>
EOF

# A minimal KDE/GNOME cursors_scalable theme: per-cursor directory with an
# SVG and metadata.json carrying the hotspot in nominal-size pixels.
cat > "$SCALABLE/cursors_scalable/left_ptr/left_ptr.svg" <<'EOF'
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 32 32" width="32" height="32">
  <path d="M4 4 L28 16 L4 28 Z" fill="#00ff00" stroke="#000000" stroke-width="2"/>
</svg>
EOF
cat > "$SCALABLE/cursors_scalable/left_ptr/metadata.json" <<'EOF'
[{"filename": "left_ptr.svg", "hotspot_x": 4, "hotspot_y": 4, "nominal_size": 24}]
EOF

point_theme() {
  sed -i "s|^theme = \".*\"|theme = \"$1\"|" "$UMBRIEL_CONFIG"
  "$UMBRIEL" msg config-reload > /dev/null
}

cursor_state() {
  "$UMBRIEL" cursor-state --json 2>/dev/null || true
}

await_image() {
  local label=$1 expression=$2 state=
  for _ in $(seq 80); do
    state=$(cursor_state)
    if jq -e "$expression" <<< "$state" > /dev/null 2>&1; then
      return 0
    fi
    sleep 0.05
  done
  echo "$label did not reach the expected cursor state: ${state:-no response}"
  return 1
}

# Switch [input.cursor] to the SVG backend. The harness config already carries
# theme/size under [input.cursor] because xcursor-theme=true.
sed -i '/^\[input.cursor\]$/a backend = "svg"' "$UMBRIEL_CONFIG"
point_theme "$THEME"

"$POINTER" 1280 720 move 640 360 > /dev/null
await_image "svg cursor" '.image.texture_width == 192 and .image.texture_height == 96 and .image.render_width == 48 and .image.render_height == 24'

# The two-frame default cursor cycles: the portrait second frame renders as a
# 48x96 texture. Polling catches whichever frame is up.
await_image "svg animation frame" '.image.texture_width == 48 and .image.texture_height == 96'

# A theme directory without the requested name resolves through the Xcursor
# manager instead, using the harness theme selected by XCURSOR_THEME.
point_theme "$EMPTY"
"$POINTER" 1280 720 move 641 360 > /dev/null
await_image "xcursor fallback" '.image.texture_width == 3 and .image.texture_height == 3'

# A 32x32 scalable canvas with nominal size 24 renders at 32 logical pixels.
point_theme "$SCALABLE"
"$POINTER" 1280 720 move 642 360 > /dev/null
await_image "scalable cursor" '.image.texture_width == 128 and .image.texture_height == 128 and .image.render_width == 32 and .image.render_height == 32'

# Reject a whole theme that exceeds a load budget, then repair it and reload
# unchanged settings. This exercises recovery from a load failure without a
# worker crash or a configuration-diff shortcut hiding the transition.
LIMITED=$UMBRIEL_RUNTIME_DIR/limited-cursors
mkdir -p "$LIMITED"
cp "$SCALABLE/cursors_scalable/left_ptr/left_ptr.svg" "$LIMITED/default.svg"
head -c 262145 /dev/zero | tr '\0' ' ' > "$LIMITED/theme.toml"
point_theme "$LIMITED"
await_lines "$UMBRIEL_LOG" ".*rejecting SVG cursor theme.*limited-cursors" 1 0.05
await_image "over-budget theme fallback" '.image.texture_width == 3 and .image.texture_height == 3'
printf '[theme]\nhotspot_x = 0\nhotspot_y = 0\n' > "$LIMITED/theme.toml"
"$UMBRIEL" msg config-reload > /dev/null
await_image "repaired theme" '.image.texture_width == 96 and .image.texture_height == 96'

# Starting directly in SVG mode must preserve the inherited Xcursor theme for
# clients and subsequent cursor-manager reloads.
STARTUP=$UMBRIEL_RUNTIME_DIR/startup
mkdir -p "$STARTUP"
chmod 700 "$STARTUP"
cat > "$STARTUP/config.toml" <<EOF
[general]
xwayland = false
show_cheatsheet = false
autostart = []

[input.cursor]
backend = "svg"
theme = "$EMPTY"
size = 24
EOF
env -u WAYLAND_DISPLAY -u DISPLAY -u UMBRIEL_SOCKET -u DBUS_SESSION_BUS_ADDRESS \
  DBUS_SYSTEM_BUS_ADDRESS="unix:path=$STARTUP/no-system-bus" \
  XDG_RUNTIME_DIR="$STARTUP" XDG_STATE_HOME="$STARTUP/state" WLR_BACKENDS=headless \
  WLR_LIBINPUT_NO_DEVICES=1 WLR_HEADLESS_OUTPUTS=1 UMBRIEL_CONFIG_WATCH=0 \
  "$UMBRIEL" -c "$STARTUP/config.toml" -s "printenv XCURSOR_THEME > $STARTUP/exported-theme" \
  > "$STARTUP/server.log" 2>&1 &
startup_pid=$!
trap 'kill "$startup_pid" 2>/dev/null || true; wait "$startup_pid" 2>/dev/null || true' EXIT
for _ in $(seq 100); do
  [[ -s "$STARTUP/exported-theme" ]] && break
  kill -0 "$startup_pid"
  sleep 0.05
done
if [[ ! -s "$STARTUP/exported-theme" || $(< "$STARTUP/exported-theme") != "$XCURSOR_THEME" ]]; then
  echo "SVG startup did not preserve the inherited Xcursor theme"
  exit 1
fi
if grep -F "$EMPTY/theme.toml" "$STARTUP/server.log" > /dev/null; then
  echo "missing optional theme.toml produced a warning"
  exit 1
fi
env XDG_RUNTIME_DIR="$STARTUP" WAYLAND_DISPLAY=wayland-0 "$POINTER" 1280 720 move 640 360 > /dev/null
printf '[theme\n' > "$EMPTY/theme.toml"
sed -i 's/^size = 24$/size = 48/' "$STARTUP/config.toml"
UMBRIEL_SOCKET="$STARTUP/umbriel-wayland-0.sock" "$UMBRIEL" msg config-reload > /dev/null
await_lines "$STARTUP/server.log" ".*ignoring invalid $EMPTY/theme.toml" 1 0.05
if ! grep -F "ignoring invalid $EMPTY/theme.toml" "$STARTUP/server.log" > /dev/null; then
  echo "invalid theme.toml did not produce a warning"
  exit 1
fi
rm "$EMPTY/theme.toml"
state=
for _ in $(seq 80); do
  state=$(UMBRIEL_SOCKET="$STARTUP/umbriel-wayland-0.sock" "$UMBRIEL" cursor-state --json)
  jq -e '.image.texture_width == 6 and .image.texture_height == 6' <<< "$state" > /dev/null && break
  sleep 0.05
done
if ! jq -e '.image.texture_width == 6 and .image.texture_height == 6' <<< "$state" > /dev/null; then
  echo "SVG startup lost its fallback theme after reload: $state"
  exit 1
fi

# Exercise a real filtered render, then kill the worker before the uncached
# second frame. The timer must fall back and an unchanged config reload must
# replace the dead worker. Keep using this existing private startup instance.
(
  export UMBRIEL_SOCKET="$STARTUP/umbriel-wayland-0.sock"
  export XDG_RUNTIME_DIR="$STARTUP" WAYLAND_DISPLAY=wayland-0
  WORKER_THEME="$STARTUP/worker-theme"
  cp -r "$THEME" "$WORKER_THEME"
  sed -i 's/delays = \[60, 60\]/delays = [2000, 2000]/' "$WORKER_THEME/theme.toml"
  cat > "$WORKER_THEME/default/f0.svg" <<'EOF'
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 48 24">
  <defs><filter id="blur"><feGaussianBlur stdDeviation="0.7"/></filter></defs>
  <rect x="2" y="2" width="44" height="20" fill="red" filter="url(#blur)"/>
</svg>
EOF
  sed -i "s|^theme = \".*\"|theme = \"$WORKER_THEME\"|; s/^size = 48$/size = 24/" "$STARTUP/config.toml"
  "$UMBRIEL" msg config-reload > /dev/null
  "$POINTER" 1280 720 move 640 360 > /dev/null
  await_image "filtered worker cursor" '.image.texture_width == 192 and .image.texture_height == 96'
  worker_pid=$(pgrep -P "$startup_pid" -f -- '--cursor-svg-theme-worker')
  [[ $worker_pid =~ ^[0-9]+$ ]] || { echo "expected one SVG worker, got $worker_pid"; exit 1; }
  kill -KILL "$worker_pid"

  # Cached pixels remain owned by the compositor after the helper dies.
  grim -c -o HEADLESS-1 "$STARTUP/filtered-cursor.png"
  read -r red green blue < <("$UMBRIEL_PIXEL_PROBE" "$STARTUP/filtered-cursor.png" pixel 652 354)
  if ((red < 200 || green > 40 || blue > 40)); then
    echo "filtered cursor pixels were lost after worker exit: $red $green $blue"
    exit 1
  fi
  "$UMBRIEL" msg spawn "printf ok > '$STARTUP/spawn-after-filter'" > /dev/null
  for _ in $(seq 80); do
    [[ -s $STARTUP/spawn-after-filter ]] && break
    sleep 0.05
  done
  [[ $(< "$STARTUP/spawn-after-filter") == ok ]]
  await_image "failed animation fallback" '.image.texture_width == 3 and .image.texture_height == 3'
  "$UMBRIEL" msg config-reload > /dev/null
  await_image "worker reload recovery" '.image.texture_width == 192 and .image.texture_height == 96'
  replacement_pid=$(pgrep -P "$startup_pid" -f -- '--cursor-svg-theme-worker')
  [[ $replacement_pid =~ ^[0-9]+$ && $replacement_pid != "$worker_pid" ]]


  # Stop a fresh helper before its second frame. A pending render must leave
  # IPC and cursor hiding responsive; completion while hidden only fills cache.
  sed -i 's/delays = \[2000, 2000\]/delays = [500, 500]/' "$WORKER_THEME/theme.toml"
  sed -i 's/^size = 24$/size = 25/' "$STARTUP/config.toml"
  "$UMBRIEL" msg config-reload > /dev/null
  await_image "resized async cursor" '.image.texture_width == 200 and .image.texture_height == 100'
  async_pid=$(pgrep -P "$startup_pid" -f -- '--cursor-svg-theme-worker')
  kill -STOP "$async_pid"
  await_image "pending async frame fallback" '.image.texture_width == 3 and .image.texture_height == 3'
  if ! grep -Eq '^State:.*T' "/proc/$async_pid/status"; then
    echo "pending render waited for helper failure instead of leaving the compositor responsive"
    exit 1
  fi
  timeout 0.5 "$UMBRIEL" msg spawn "printf ok > '$STARTUP/spawn-while-stopped'" > /dev/null
  timeout 0.5 "$UMBRIEL" msg cursor-hide > /dev/null
  await_image "hidden pending cursor" '.image == null'
  kill -CONT "$async_pid"
  # The worker returns to a socket read after publishing the pending frame.
  for _ in $(seq 80); do
    grep -Eq '^State:.*S' "/proc/$async_pid/status" && break
    sleep 0.01
  done
  for _ in $(seq 3); do
    await_image "hidden completion" '.image == null'
  done
  kill -KILL "$async_pid"
  "$POINTER" 1280 720 move 641 360 > /dev/null
  await_image "cached first frame after show" '.image.texture_width == 200 and .image.texture_height == 100'
  await_image "cached late frame after show" '.image.texture_width == 50 and .image.texture_height == 100'
  [[ $(< "$STARTUP/spawn-while-stopped") == ok ]]
)

# Restore the empty theme for the configured-environment startup check below.
sed -i "s|^theme = \".*\"|theme = \"$EMPTY\"|" "$STARTUP/config.toml"
kill "$startup_pid"
wait "$startup_pid"
trap - EXIT

# A configured startup environment overrides the inherited theme even though
# it is exported after the cursor manager is constructed.
sed -i 's/^size = 48$/size = 24/' "$STARTUP/config.toml"
printf '\n[environment]\nXCURSOR_THEME = "%s"\n' "$XCURSOR_THEME" >> "$STARTUP/config.toml"
rm "$STARTUP/exported-theme"
env -u WAYLAND_DISPLAY -u DISPLAY -u UMBRIEL_SOCKET -u DBUS_SESSION_BUS_ADDRESS \
  XCURSOR_THEME=nonexistent-startup-theme DBUS_SYSTEM_BUS_ADDRESS="unix:path=$STARTUP/no-system-bus" \
  XDG_RUNTIME_DIR="$STARTUP" XDG_STATE_HOME="$STARTUP/state" WLR_BACKENDS=headless \
  WLR_LIBINPUT_NO_DEVICES=1 WLR_HEADLESS_OUTPUTS=1 UMBRIEL_CONFIG_WATCH=0 \
  "$UMBRIEL" -c "$STARTUP/config.toml" -s "printenv XCURSOR_THEME > $STARTUP/exported-theme" \
  > "$STARTUP/server.log" 2>&1 &
startup_pid=$!
trap 'kill "$startup_pid" 2>/dev/null || true; wait "$startup_pid" 2>/dev/null || true' EXIT
for _ in $(seq 100); do
  [[ -s "$STARTUP/exported-theme" ]] && break
  kill -0 "$startup_pid"
  sleep 0.05
done
if [[ ! -s "$STARTUP/exported-theme" || $(< "$STARTUP/exported-theme") != "$XCURSOR_THEME" ]]; then
  echo "configured Xcursor theme was not exported on SVG startup"
  exit 1
fi
env XDG_RUNTIME_DIR="$STARTUP" WAYLAND_DISPLAY=wayland-0 "$POINTER" 1280 720 move 640 360 > /dev/null
state=
for _ in $(seq 80); do
  state=$(UMBRIEL_SOCKET="$STARTUP/umbriel-wayland-0.sock" "$UMBRIEL" cursor-state --json)
  jq -e '.image.texture_width == 3 and .image.texture_height == 3' <<< "$state" > /dev/null && break
  sleep 0.05
done
if ! jq -e '.image.texture_width == 3 and .image.texture_height == 3' <<< "$state" > /dev/null; then
  echo "SVG cursor did not use the configured startup Xcursor theme: $state"
  exit 1
fi
kill "$startup_pid"
wait "$startup_pid"
trap - EXIT

echo "SVG rendering, animation, async responsiveness, hidden completion, budget/worker recovery, pixels, and fallback work"
