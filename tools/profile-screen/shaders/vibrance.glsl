const float VIBRANCE = 0.85; // Boosts mid-saturation colors without flattening subtle gray reflections
const float WARMTH   = 0.30; // Warm tone without wiping out cool blue highlights
const float CONTRAST = 0.35; // Clean midtone punch without crushing shadows or clipping highlights

const vec3 LUMA_W       = vec3(0.2126, 0.7152, 0.0722);
const vec3 WARMTH_SCALE = vec3(1.0 + WARMTH * 0.15, 1.0, 1.0 - WARMTH * 0.45);

vec4 screen(vec2 uv) {
    vec4 pix = umbriel_sample(uv);
    vec3 c   = pix.rgb;

    // 1. Midtone S-curve (preserves near-black shadow details & near-white specular reflections)
    c += CONTRAST * c * (c - 1.0) * (1.0 - 2.0 * c);

    // 2. Reflection-safe vibrance (protects near-gray tints & soft highlights from clipping)
    float luma       = dot(c, LUMA_W);
    float max_c      = max(max(c.r, c.g), c.b);
    float min_c      = min(min(c.r, c.g), c.b);
    float saturation = max_c - min_c;
    float highlight_guard = 1.0 - smoothstep(0.65, 1.0, max_c);
    float vibrance   = (1.0 - saturation) * smoothstep(0.02, 0.18, saturation) * highlight_guard * VIBRANCE;

    c = mix(vec3(luma), c, 1.0 + vibrance) * WARMTH_SCALE;

    return vec4(clamp(c, 0.0, 1.0), pix.a);
}
