#!/usr/bin/env bash
# Reuse the frozen pixel comparison with the background cache enabled. With
# UMBRIEL_EXPERIMENT_FULL_BLUR_CACHE=1 this compares the retained full image
# against an independently upsampled reference, including config invalidation.
set -euo pipefail
export BLUR_COMPOSITE_OPTIMIZED=1
source "$UMBRIEL_REPO/tests/harness/checks/render/blur_composite.sh"

"$UMBRIEL" msg overview-close > /dev/null
"$UMBRIEL" clock-advance 5000
cat >> "$UMBRIEL_CONFIG" <<'CONFIG'
[animation.workspaces]
style = "slide"
duration_ms = 5000
curve = "linear"
CONFIG
"$UMBRIEL" msg config-reload > /dev/null
"$UMBRIEL" msg workspace-switch 2 > /dev/null
"$UMBRIEL" clock-advance 1250
compare "quarter workspace slide"
"$UMBRIEL" clock-advance 1250
compare "half workspace slide"
"$UMBRIEL" clock-advance 5000

"$UMBRIEL" msg workspace-switch 1 > /dev/null
"$UMBRIEL" clock-advance 5000
cat >> "$UMBRIEL_CONFIG" <<'CONFIG'
[output."HEADLESS-1"]
scale = 1.25
CONFIG
"$UMBRIEL" msg config-reload > /dev/null
"$UMBRIEL" clock-advance 5000
compare "fractional-scale rounded blur"
sed -i 's/^corner_radius = 24$/corner_radius = 100/' "$UMBRIEL_CONFIG"
"$UMBRIEL" msg config-reload > /dev/null
"$UMBRIEL" clock-advance 5000
compare "large corners and small interiors"
