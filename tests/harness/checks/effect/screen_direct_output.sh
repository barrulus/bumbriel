#!/usr/bin/env bash
# Compare the guarded direct output path with the original copy/effect/copy
# pipeline at frozen times. Captures include effects; unfiltered captures and
# cursor slots separately exercise fallback behaviour.
set -euo pipefail
source "$UMBRIEL_HARNESS_LIB"

cat > "$UMBRIEL_RUNTIME_DIR/direct.glsl" <<'GLSL'
vec4 screen(vec2 uv) {
    vec4 c = umbriel_sample(clamp(uv + vec2(0.017, 0.0), vec2(0.0), vec2(1.0)));
    return vec4(vec3(c.a) - c.rgb, c.a);
}
GLSL
cat > "$UMBRIEL_RUNTIME_DIR/alpha.glsl" <<'GLSL'
vec4 screen(vec2 uv) { return vec4(0.6, 0.2, 0.1, 0.0); }
GLSL
cat > "$UMBRIEL_RUNTIME_DIR/cursor.glsl" <<'GLSL'
vec4 cursor(vec2 uv) { return vec4(0.0, 1.0, 0.0, 1.0); }
GLSL
cat >> "$UMBRIEL_CONFIG" <<'CONFIG'
[animation.windows_in]
enabled = false
[animation.workspaces]
enabled = true
style = "slide"
duration_ms = 5000
curve = "linear"
[appearance]
corner_radius = 24
[appearance.shadow]
enabled = false
[appearance.blur]
enabled = true
optimized = true
passes = 2
radius = 3
noise = 0.0
[effects]
screen = "direct"
in_capture = true
[effects.preset.direct]
kind = "screen"
shader = "direct.glsl"
[effects.preset.alpha]
kind = "screen"
shader = "alpha.glsl"
[effects.preset.cursor]
kind = "cursor"
shader = "cursor.glsl"
radius = 40
[[window_rule]]
match.title = "^screen-direct$"
opacity = 0.85
blur = true
CONFIG
"$UMBRIEL" msg config-reload > /dev/null
"$UMBRIEL_LAYER_CLIENT" HEADLESS-1 0 > "$UMBRIEL_RUNTIME_DIR/layer.log" 2>&1 &
await_lines "$UMBRIEL_RUNTIME_DIR/layer.log" ready 1
"$UMBRIEL_FRACTIONAL_CLIENT" screen-direct > "$UMBRIEL_RUNTIME_DIR/window.log" 2>&1 &
await_lines "$UMBRIEL_RUNTIME_DIR/window.log" mapped 1
"$UMBRIEL" settle > /dev/null
"$UMBRIEL" clock-freeze > /dev/null

compare() {
  local label=$1 largest differing
  "$UMBRIEL" screen-output-direct off > /dev/null
  grim -o HEADLESS-1 "$UMBRIEL_RUNTIME_DIR/reference.png"
  "$UMBRIEL" screen-output-direct on > /dev/null
  grim -o HEADLESS-1 "$UMBRIEL_RUNTIME_DIR/direct.png"
  read -r largest differing < <("$UMBRIEL_PIXEL_PROBE" "$UMBRIEL_RUNTIME_DIR/reference.png" diff "$UMBRIEL_RUNTIME_DIR/direct.png")
  if ((largest > 1)); then
    echo "$label: direct output differs by $largest in $differing pixels"
    exit 1
  fi
}
compare "cached blur and displaced screen sampling"
"$UMBRIEL" msg workspace-switch 2 > /dev/null
"$UMBRIEL" clock-advance 1250 > /dev/null
compare "quarter workspace slide"
"$UMBRIEL" clock-advance 1250 > /dev/null
compare "half workspace slide"
"$UMBRIEL" clock-advance 5000 > /dev/null
"$UMBRIEL" msg workspace-switch 1 > /dev/null
"$UMBRIEL" clock-advance 5000 > /dev/null
"$UMBRIEL" msg effect-screen-set alpha > /dev/null
compare "zero-alpha RGB on opaque output"
"$UMBRIEL" msg effect-screen-set off > /dev/null
compare "effect disabled after direct output"
"$UMBRIEL" msg effect-screen-set direct > /dev/null
sed -i 's/^in_capture = true$/in_capture = false/' "$UMBRIEL_CONFIG"
"$UMBRIEL" msg config-reload > /dev/null
compare "unfiltered capture fallback"
sed -i 's/^in_capture = false$/in_capture = true/' "$UMBRIEL_CONFIG"
"$UMBRIEL" msg config-reload > /dev/null
"$UMBRIEL" msg effect-cursor-set cursor > /dev/null
"$UMBRIEL_POINTER_CLIENT" 1280 720 move 300 300 > /dev/null
compare "cursor slot fallback"
echo 'direct SDR screen output matches the original path through slides, alpha, toggles and captures'
