// Distances are logical pixels: positive outside the glass, negative inside the casing's outer edge.
vec4 frame(vec2 uv) {
  float inner = umbriel_frame_inner_distance(uv);
  float outer = -umbriel_frame_outer_distance(uv);
  float bevel = smoothstep(0.0, 3.0, min(inner, outer));
  float glassLip = 1.0 - smoothstep(0.0, 2.0, inner);
  float light = mix(0.16, 0.29, 1.0 - uv.y);
  vec3 casing = vec3(light) * mix(0.65, 1.0, bevel);
  casing = mix(casing, vec3(0.045, 0.055, 0.06), glassLip);
  casing += vec3(0.025, 0.035, 0.045) * umbriel_frame_focused;
  return vec4(casing, 1.0);
}
