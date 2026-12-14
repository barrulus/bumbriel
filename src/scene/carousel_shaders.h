#pragma once

namespace umbriel {
  inline constexpr const char* kCarouselProjection = R"(
uniform vec3 carousel_inverse[3];
uniform vec4 carousel_domain;
uniform vec4 carousel_source;
vec4 animation(vec2 uv) {
  vec3 p = vec3((uv - carousel_domain.xy) / carousel_domain.zw, 1.0);
  vec3 q = vec3(dot(carousel_inverse[0], p), dot(carousel_inverse[1], p), dot(carousel_inverse[2], p));
  if (q.z <= 0.0) return vec4(0.0);
  vec2 source = q.xy / q.z;
  if (any(lessThan(source, vec2(0.0))) || any(greaterThan(source, vec2(1.0)))) return vec4(0.0);
  return umbriel_sample(carousel_source.xy + source * carousel_source.zw);
}
)";

  // Static sky: it schedules no frames while the overview is at rest.
  inline constexpr const char* kCarouselBackdrop = R"(
float star_hash(vec2 p) {
  return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453);
}
vec4 animation(vec2 uv) {
  vec2 p = (uv - 0.5) * vec2(umbriel_size.x / umbriel_size.y, 1.0);
  float cloud = exp(-pow((p.y + 0.25 * sin(p.x * 4.0)) * 4.0, 2.0));
  cloud *= 0.45 + 0.2 * sin(p.x * 9.0 + sin(p.y * 13.0));
  vec3 gas = mix(vec3(0.28, 0.16, 0.42), vec3(0.12, 0.35, 0.36), smoothstep(-0.8, 0.8, p.x));
  vec2 cell = floor((p + 2.0) * 100.0);
  vec2 local = fract((p + 2.0) * 100.0);
  vec2 centre = vec2(star_hash(cell + 3.1), star_hash(cell + 7.9));
  float star = step(0.965, star_hash(cell)) * (1.0 - smoothstep(0.0, 0.12, length(local - centre)));
  vec3 color = vec3(0.025, 0.025, 0.045) + cloud * gas + star * vec3(0.9, 0.85, 0.8);
  float alpha = smoothstep(0.0, 1.0, umbriel_clamped_progress);
  return vec4(color * alpha, alpha);
}
)";
} // namespace umbriel
