#!/usr/bin/env bash
# Exercise background rebuilds and small child updates with a screen effect
# active. Reuse the independent expected-pixel and callback-idle assertions.
set -euo pipefail
cat > "$UMBRIEL_RUNTIME_DIR/dynamic-pass.glsl" <<'GLSL'
vec4 screen(vec2 uv) { return umbriel_sample(uv); }
GLSL
cat >> "$UMBRIEL_CONFIG" <<'CONFIG'
[effects]
screen = "dynamic-pass"
in_capture = true
[effects.preset.dynamic-pass]
kind = "screen"
shader = "dynamic-pass.glsl"
CONFIG
source "$UMBRIEL_REPO/tests/harness/checks/render/optimized_blur_idle.sh"

# Restore the layer origin and alternate a 200x200 child many times. A distant
# pixel must stay unchanged while the child pixel changes, including after moves.
layer_command margins reset-origin 0 0 0 0
layer_command color stable-green FF00FF00
layer_command child-move child-origin 0 0
sample > /dev/null
read -r fixed_r fixed_g fixed_b < <("$UMBRIEL_PIXEL_PROBE" "$IMAGE" pixel 700 500)
for index in $(seq 1 12); do
  if ((index % 2)); then
    layer_command child-color "small-$index" FFFF0000
    read -r r g b < <(sample)
    ((r > g + 40 && r > b + 40)) || { echo "stale red child at $index: $r,$g,$b"; exit 1; }
  else
    layer_command child-color "small-$index" FF0000FF
    read -r r g b < <(sample)
    ((b > r + 40 && b > g + 40)) || { echo "stale blue child at $index: $r,$g,$b"; exit 1; }
  fi
  read -r r g b < <("$UMBRIEL_PIXEL_PROBE" "$IMAGE" pixel 700 500)
  ((r == fixed_r && g == fixed_g && b == fixed_b)) || { echo "small update corrupted untouched background: $r,$g,$b"; exit 1; }
done
echo 'screen effects preserve repeated background and small child updates without stale or double-filtered pixels'
