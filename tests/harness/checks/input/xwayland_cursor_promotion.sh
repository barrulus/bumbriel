#!/usr/bin/env bash
# harness: xwayland=true
# harness: xcursor-theme=true
# A theme cursor submitted through Xwayland is promoted to Umbriel's named,
# output-scale-aware cursor. An exact-geometry custom image stays client-owned,
# returning to the theme promotes it again, and native cursor surfaces are never
# candidates for the Xwayland-only matcher.
set -euo pipefail
source "$UMBRIEL_HARNESS_LIB"

readonly X_CLIENT="${UMBRIEL_XWAYLAND_CURSOR_CLIENT:-./build-debug/tests/xwayland-cursor-client}"
readonly NATIVE_CLIENT="${UMBRIEL_WAYLAND_CURSOR_CLIENT:-./build-debug/tests/wayland-cursor-client}"
readonly POINTER="${UMBRIEL_POINTER_CLIENT:-./build-debug/tests/pointer-client}"
readonly X_LOG="$UMBRIEL_RUNTIME_DIR/xwayland-cursor.log"
readonly NATIVE_LOG="$UMBRIEL_RUNTIME_DIR/wayland-cursor.log"
readonly X_CONTROL="$UMBRIEL_RUNTIME_DIR/xwayland-cursor-control"
readonly X_TITLE=xwayland-cursor-promotion
readonly NATIVE_TITLE=wayland-cursor-control
readonly OUTPUT_W=640
readonly OUTPUT_H=360
readonly CURSOR_BASE=3
readonly CURSOR_SCALED=6

if [[ ! -x $X_CLIENT || ! -x $NATIVE_CLIENT || ! -x $POINTER || -z ${DISPLAY:-} ]]; then
  echo "cursor promotion helpers or the private DISPLAY are not available"
  exit 1
fi

cat >> "$UMBRIEL_CONFIG" <<'EOF'

[animation]
enabled = false

[output."HEADLESS-1"]
scale = 2
EOF
"$UMBRIEL" msg config-reload > /dev/null

cursor_state() {
  "$UMBRIEL" cursor-state --json 2>/dev/null || true
}

await_state() {
  local label=$1 expression=$2 state=
  for _ in $(seq 80); do
    state=$(cursor_state)
    if jq -e "$expression" <<< "$state" > /dev/null 2>&1; then
      CURSOR_STATE=$state
      return 0
    fi
    sleep 0.05
  done
  echo "$label did not reach the expected cursor state: ${state:-no response}"
  echo "X11 log: $(tr '\n' '|' < "$X_LOG" 2>/dev/null || true)"
  echo "native log: $(tr '\n' '|' < "$NATIVE_LOG" 2>/dev/null || true)"
  return 1
}

await_window() {
  local title=$1 log=$2 windows=
  for _ in $(seq 80); do
    windows=$("$UMBRIEL" windows --json)
    if jq -e --arg title "$title" 'any(.[]; .title == $title)' <<< "$windows" > /dev/null; then
      return 0
    fi
    sleep 0.05
  done
  echo "$title did not map: $windows"
  echo "client log: $(tr '\n' '|' < "$log" 2>/dev/null || true)"
  return 1
}

focus_and_enter() {
  local title=$1 window id x y
  window=$("$UMBRIEL" windows --json | jq -c --arg title "$title" '.[] | select(.title == $title)')
  id=$(jq -r '.id' <<< "$window")
  "$UMBRIEL" msg window-focus "$id" > /dev/null
  window=$("$UMBRIEL" windows --json | jq -c --arg title "$title" '.[] | select(.title == $title)')
  x=$(jq -r '(.x + .w / 2 | round)' <<< "$window")
  y=$(jq -r '(.y + .h / 2 | round)' <<< "$window")
  "$POINTER" "$OUTPUT_W" "$OUTPUT_H" move "$x" "$y" > /dev/null
}

mkfifo "$X_CONTROL"
exec {x_control_fd}<> "$X_CONTROL"
"$X_CLIENT" "$X_TITLE" <&"$x_control_fd" > "$X_LOG" 2>&1 &
await_window "$X_TITLE" "$X_LOG"
focus_and_enter "$X_TITLE"

CURSOR_STATE=
await_state "the initial X11 theme image" \
  ".source == \"xcursor\" and .name == \"default\" and .xwayland == true
   and .image.texture_width == $CURSOR_SCALED and .image.texture_height == $CURSOR_SCALED
   and .image.render_width == $CURSOR_SCALED and .image.render_height == $CURSOR_SCALED"

echo hotspot >&"$x_control_fd"
await_state "the matching X11 pixels with a different hotspot" \
  ".source == \"surface\" and .name == \"\" and .xwayland == true
   and .image.texture_width == $CURSOR_BASE and .image.texture_height == $CURSOR_BASE
   and .image.render_width == $CURSOR_SCALED and .image.render_height == $CURSOR_SCALED"

echo theme >&"$x_control_fd"
await_state "the X11 theme image restored after the hotspot mismatch" \
  ".source == \"xcursor\" and .name == \"default\" and .xwayland == true
   and .image.texture_width == $CURSOR_SCALED and .image.texture_height == $CURSOR_SCALED
   and .image.render_width == $CURSOR_SCALED and .image.render_height == $CURSOR_SCALED"

echo custom >&"$x_control_fd"
await_state "the unmatched X11 cursor image" \
  ".source == \"surface\" and .name == \"\" and .xwayland == true
   and .image.texture_width == $CURSOR_BASE and .image.texture_height == $CURSOR_BASE
   and .image.render_width == $CURSOR_SCALED and .image.render_height == $CURSOR_SCALED"

echo theme >&"$x_control_fd"
await_state "the restored X11 theme image" \
  ".source == \"xcursor\" and .name == \"default\" and .xwayland == true
   and .image.texture_width == $CURSOR_SCALED and .image.texture_height == $CURSOR_SCALED
   and .image.render_width == $CURSOR_SCALED and .image.render_height == $CURSOR_SCALED"

# A theme reload must reclassify the current image in both directions without
# waiting for Xwayland to submit the cursor again.
sed -i 's/^size = 24$/size = 48/' "$UMBRIEL_CONFIG"
"$UMBRIEL" msg config-reload > /dev/null
await_state "the old X11 theme image after selecting a different base size" \
  ".source == \"surface\" and .name == \"\" and .xwayland == true
   and .image.texture_width == $CURSOR_BASE and .image.texture_height == $CURSOR_BASE
   and .image.render_width == $CURSOR_SCALED and .image.render_height == $CURSOR_SCALED"

sed -i 's/^size = 48$/size = 24/' "$UMBRIEL_CONFIG"
"$UMBRIEL" msg config-reload > /dev/null
await_state "the X11 theme image promoted again after restoring the base size" \
  ".source == \"xcursor\" and .name == \"default\" and .xwayland == true
   and .image.texture_width == $CURSOR_SCALED and .image.texture_height == $CURSOR_SCALED
   and .image.render_width == $CURSOR_SCALED and .image.render_height == $CURSOR_SCALED"

# A native client-owned cursor containing the same scale-1 theme pixels remains
# a surface even though the X11 fixture has established a match. This is the
# ownership gate against changing native Wayland cursor semantics.
"$NATIVE_CLIENT" "$NATIVE_TITLE" > "$NATIVE_LOG" 2>&1 &
await_window "$NATIVE_TITLE" "$NATIVE_LOG"
focus_and_enter "$NATIVE_TITLE"
await_state "the native matching theme cursor" \
  ".source == \"surface\" and .name == \"\" and .xwayland == false
   and .image.texture_width == $CURSOR_BASE and .image.texture_height == $CURSOR_BASE
   and .image.render_width == $CURSOR_SCALED and .image.render_height == $CURSOR_SCALED"

# Re-entering the X11 window must replay and promote the client's last theme
# cursor without requiring the application to recreate it.
focus_and_enter "$X_TITLE"
await_state "the replayed X11 theme image" \
  ".source == \"xcursor\" and .name == \"default\" and .xwayland == true
   and .image.texture_width == $CURSOR_SCALED and .image.texture_height == $CURSOR_SCALED
   and .image.render_width == $CURSOR_SCALED and .image.render_height == $CURSOR_SCALED"

# The fallback must use XCURSOR_THEME, not the unrelated system default, so
# the current X11 image remains promotable after enabling the SVG backend.
readonly SVG_THEME="$UMBRIEL_RUNTIME_DIR/svg-cursors"
mkdir -p "$SVG_THEME"
cat > "$SVG_THEME/theme.toml" <<'EOF'
[cursor.default]
hotspot_x = 0.0
hotspot_y = 0.0
frames = ["f0.svg", "f1.svg"]
delays = [100, 100]

[cursor.e-resize]
hotspot_x = 0.5
hotspot_y = 0.5
frames = ["f0.svg", "f1.svg"]
delays = [100, 100]
EOF
cat > "$SVG_THEME/f0.svg" <<'EOF'
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24"><rect width="24" height="24"/></svg>
EOF
cat > "$SVG_THEME/f1.svg" <<'EOF'
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 48 24"><rect width="48" height="24"/></svg>
EOF
# The existing X11 client's "custom" cursor differs from the theme cursor
# only in its last pixel. Make both images frames of the fallback theme so
# alternating them simulates Xwayland submitting an animated Xcursor.
python3 - "$XCURSOR_PATH/$XCURSOR_THEME/cursors/default" <<'PY'
import struct
import sys

white, dark, clear = 0xffffffff, 0xff202020, 0
first = [white, clear, clear, white, dark, clear, white, white, white]
second = first.copy()
second[-1] = 0xffff00ff
image_type = 0xfffd0002
chunks = [
    struct.pack("<9I", 36, image_type, 24, 1, 3, 3, 1, 1, 40)
    + struct.pack("<9I", *pixels)
    for pixels in (first, second)
]
offset = 16 + 12 * len(chunks)
tocs = []
for chunk in chunks:
    tocs.append(struct.pack("<3I", image_type, 24, offset))
    offset += len(chunk)
with open(sys.argv[1], "wb") as target:
    target.write(struct.pack("<4I", 0x72756358, 16, 0x10000, 2))
    target.write(b"".join(tocs) + b"".join(chunks))
PY
sed -i '/^\[input.cursor\]$/a backend = "svg"' "$UMBRIEL_CONFIG"
sed -i "s|^theme = \".*\"|theme = \"$SVG_THEME\"|" "$UMBRIEL_CONFIG"
"$UMBRIEL" msg config-reload > /dev/null
await_state "the promoted SVG cursor's first frame" \
  '.source == "xcursor" and .xwayland == true and .image.texture_width == 96 and .image.texture_height == 96'
await_state "the promoted SVG cursor's second frame" \
  '.source == "xcursor" and .xwayland == true and .image.texture_width == 192 and .image.texture_height == 96'

# Matching X11 animation frames must not restart the SVG animation.
seen_second=false
for _ in $(seq 20); do
  echo custom >&"$x_control_fd"
  sleep 0.04
  state=$(cursor_state)
  if ! jq -e '.source == "xcursor" and .xwayland == true' <<< "$state" > /dev/null; then
    echo "X11 animation frame was not promoted: $state"
    exit 1
  fi
  if jq -e '.image.texture_width == 192' <<< "$state" > /dev/null; then
    seen_second=true
  fi
  echo theme >&"$x_control_fd"
  sleep 0.04
done
if [[ $seen_second != true ]]; then
  echo "X11 cursor updates kept restarting the SVG animation"
  exit 1
fi

# A client-owned cursor must not be overwritten by a pending animation frame.
echo hotspot >&"$x_control_fd"
await_state "the client-owned cursor after SVG animation" \
  ".source == \"surface\" and .xwayland == true and .image.texture_width == $CURSOR_BASE"
for _ in $(seq 6); do
  state=$(cursor_state)
  if ! jq -e ".source == \"surface\" and .xwayland == true and .image.texture_width == $CURSOR_BASE" <<< "$state" > /dev/null; then
    echo "animation replaced the client-owned cursor: $state"
    exit 1
  fi
  sleep 0.05
done

# An override must animate even while the raw client surface is retained.
window=$("$UMBRIEL" windows --json | jq -c --arg title "$X_TITLE" '.[] | select(.title == $title)')
x=$(jq -r '(.x + .w - 10 | round)' <<< "$window")
y=$(jq -r '(.y + .h / 2 | round)' <<< "$window")
"$POINTER" "$OUTPUT_W" "$OUTPUT_H" move "$x" "$y" > /dev/null
pointer_hold "$OUTPUT_W" "$OUTPUT_H" mod logo -- mod none
await_state "the compositor resize cursor's first frame" \
  '.source == "surface" and .xwayland == true and .image.texture_width == 96 and .image.texture_height == 96'
await_state "the compositor resize cursor's second frame" \
  '.source == "surface" and .xwayland == true and .image.texture_width == 192 and .image.texture_height == 96'
pointer_release
await_state "the client cursor restored after the resize override" \
  ".source == \"surface\" and .xwayland == true and .image.texture_width == $CURSOR_BASE"

echo theme >&"$x_control_fd"
await_state "the restored promoted SVG animation" \
  '.source == "xcursor" and .xwayland == true and .image.texture_width == 192 and .image.texture_height == 96'

focus_and_enter "$NATIVE_TITLE"
await_state "the native client cursor after SVG animation" \
  ".source == \"surface\" and .xwayland == false and .image.texture_width == $CURSOR_BASE"
for _ in $(seq 6); do
  state=$(cursor_state)
  if ! jq -e ".source == \"surface\" and .xwayland == false and .image.texture_width == $CURSOR_BASE" <<< "$state" > /dev/null; then
    echo "animation replaced the native client cursor: $state"
    exit 1
  fi
  sleep 0.05
done

echo "Xwayland cursor promotion, SVG animation, fallback, and client-owned cursor restoration work"
