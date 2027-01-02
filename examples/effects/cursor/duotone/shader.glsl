// Preserve the current pointer's silhouette and alpha, including client cursors.
vec4 cursor_sprite(vec2 p) {
  vec4 source = umbriel_cursor_pixel(p);
  float light = dot(source.rgb, vec3(0.2126, 0.7152, 0.0722));
  vec3 ink = vec3(0.12, 0.04, 0.28);
  vec3 highlight = vec3(0.25, 1.0, 0.88);
  return vec4(ink * (source.a - light) + highlight * light, source.a);
}
