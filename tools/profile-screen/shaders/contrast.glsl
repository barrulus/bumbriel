vec4 screen(vec2 uv) {
    vec4 pix = umbriel_sample(uv);
    vec3 c = pix.rgb;
    c += 0.35 * c * (c - 1.0) * (1.0 - 2.0 * c);
    return vec4(clamp(c, 0.0, 1.0), pix.a);
}
