// A folded kite. The apex is the click point. No theme texture is needed.
float edge(vec2 p, vec2 a, vec2 b) {
  vec2 d = normalize(b - a);
  return dot(p - a, vec2(d.y, -d.x));
}

float triangle(vec2 p, vec2 a, vec2 b, vec2 c) { return max(edge(p, a, b), max(edge(p, b, c), edge(p, c, a))); }

vec4 paint(float d, vec3 colour) {
  float aa = 0.6 / umbriel_scale;
  float coverage = 1.0 - smoothstep(-aa, aa, d - 1.25);
  float fill = 1.0 - smoothstep(-aa, aa, d);
  return vec4(mix(vec3(0.06, 0.04, 0.14), colour, fill) * coverage, coverage);
}

vec4 cursor_sprite(vec2 p) {
  int shape = umbriel_cursor_shape;
  vec3 mint = vec3(0.23, 0.93, 0.95);
  // Wayland text and vertical-text shapes.
  if (shape == 9 || shape == 10) {
    vec2 q = abs(shape == 9 ? p : p.yx);
    return paint(min(max(q.x - 0.9, q.y - 10.0), max(q.x - 4.0, abs(q.y - 10.0) - 0.9)), mint);
  }
  // Rotate the same pair of arrowheads onto each resize axis.
  if (shape >= 18 && shape <= 31) {
    vec2 q = p;
    if (shape == 19 || shape == 22 || shape == 27 || shape == 31) {
      q = p.yx;
    } else if (shape == 20 || shape == 24 || shape == 28) {
      q = vec2(p.x - p.y, p.x + p.y) * 0.7071;
    } else if (shape == 21 || shape == 23 || shape == 29) {
      q = vec2(p.x + p.y, p.x - p.y) * 0.7071;
    }
    q = abs(q);
    float head = triangle(q, vec2(13.0, 0.0), vec2(6.0, 5.0), vec2(6.0, -5.0));
    return paint(min(head, max(q.x - 7.0, q.y - 1.0)), mint);
  }
  vec2 tip = vec2(0.0);
  vec2 right = vec2(21.0, 15.0);
  vec2 fold = vec2(10.0, 16.0);
  vec2 left = vec2(4.0, 26.0);
  float d = min(triangle(p, tip, right, fold), triangle(p, tip, fold, left));
  float seam = smoothstep(-0.6 / umbriel_scale, 0.6 / umbriel_scale, edge(p, tip, fold));
  vec3 colour = mix(vec3(0.52, 0.39, 1.0), mint, seam);
  if (shape == 4) {
    colour = mix(colour, vec3(1.0, 0.66, 0.12), 0.75);
  }
  return paint(d, mix(vec3(1.0), colour, smoothstep(0.0, 14.0, p.y)));
}
