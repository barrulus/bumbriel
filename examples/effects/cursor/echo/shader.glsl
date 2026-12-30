vec4 stamp(vec2 uv, vec2 at) {
#ifdef UMBRIEL_CURSOR_IMAGE
  if (umbriel_cursor_size.x > 0.0) {
    return umbriel_sample_cursor(uv, at);
  }
#endif
  // A small dot on older builds or before the first image arrives.
  return vec4(1.0 - smoothstep(2.0, 3.0, length((uv - at) * umbriel_size)));
}

vec4 cursor(vec2 uv) {
  vec4 scene = umbriel_sample(uv);
  for (int i = 0; i < 8; ++i) {
    // The compositor draws the current cursor above the trail.
    if (i >= umbriel_pointer_count - 1) {
      break;
    }
    vec4 point = umbriel_pointer_history[i];
    vec4 ghost = stamp(uv, point.xy) * (1.0 - smoothstep(0.04, 0.30, point.z));
    scene = ghost + scene * (1.0 - ghost.a);
  }
  return scene;
}
