#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <optional>

namespace umbriel {
  // Both the fragment shader and pointer picking use this inverse projective map.
  // Coordinates are normalized to the output; no physical pixel or output origin
  // enters the camera, so rotated and fractional-scale outputs use the same map.
  struct CarouselFace {
    std::array<double, 9> inverse{};
    // Native workspace bounds, normalized to the output. They can extend outside [0, 1].
    std::array<double, 4> viewport{0, 0, 1, 1};
    double depth = 0;
    bool visible = false;

    std::optional<std::array<double, 2>> source(double x, double y) const {
      if (!visible) {
        return std::nullopt;
      }
      const double w = inverse[6] * x + inverse[7] * y + inverse[8];
      if (w <= 0) {
        return std::nullopt;
      }
      const double u = (inverse[0] * x + inverse[1] * y + inverse[2]) / w;
      const double v = (inverse[3] * x + inverse[4] * y + inverse[5]) / w;
      if (u < 0 || u > 1 || v < 0 || v > 1) {
        return std::nullopt;
      }
      return std::array{viewport[0] + u * viewport[2], viewport[1] + v * viewport[3]};
    }
  };

  inline int carouselIndex(double position, size_t count) {
    if (count == 0) {
      return 0;
    }
    const auto n = static_cast<long long>(count);
    const auto index = std::llround(position) % n;
    return static_cast<int>((index + n) % n);
  }

  inline double carouselNearest(double index, double position, size_t count) {
    if (count == 0) {
      return index;
    }
    const auto n = static_cast<double>(count);
    return index + std::round((position - index) / n) * n;
  }

  inline CarouselFace carouselFace(
      size_t index, size_t count, double position, double progress, double scale, double zoom, double elevation,
      std::array<double, 4> viewport = {0, 0, 1, 1}, std::array<double, 2> sceneSize = {1, 1},
      std::array<double, 2> pan = {0, 0}
  ) {
    CarouselFace face;
    if (count == 0) {
      return face;
    }
    face.viewport = viewport;
    const double angle = count > 1 ? 2 * std::numbers::pi * (static_cast<double>(index) - position) / count : 0;
    // Two workspaces orbit as separate planes; a two-sided prism has no volume.
    // Reserve space between even equally wide faces instead of joining their
    // edges into a closed prism. Smaller workspaces retain their extra breathing room.
    const double radius = 1.18
        * sceneSize[0]
        * (count <= 1       ? 0
               : count == 2 ? 1
                            : 1 / std::tan(std::numbers::pi / count));
    const double orientation = count == 2 ? std::sin(angle) * std::numbers::pi / 3 : angle;
    const double p = std::clamp(progress, 0.0, 1.0);
    const double tilt = elevation * p;
    const double extent = std::max({1.0, sceneSize[0], sceneSize[1]});
    const double focal = 2 * extent;
    const double size = focal * std::lerp(1.0, scale * zoom / extent, p);
    const auto project = [&](double u, double v) {
      // At rest center the entire workspace, while closing lands at its native
      // scroll offset rather than moving the real windows to fit the carousel.
      const double x = 2 * (viewport[0] + u * viewport[2]) - 1 - p * (2 * viewport[0] + viewport[2] - 1);
      const double y = 2 * (viewport[1] + v * viewport[3]) - 1 - p * (2 * viewport[1] + viewport[3] - 1);
      const double px = std::cos(orientation) * x + radius * std::sin(angle);
      const double z = radius * (std::cos(angle) - 1) - std::sin(orientation) * x;
      const double py = std::cos(tilt) * y + std::sin(tilt) * z;
      const double w = focal + std::sin(tilt) * y - std::cos(tilt) * z;
      return std::array{(px * size + w) / 2 + pan[0] * p * w, (py * size + w) / 2 + pan[1] * p * w, w};
    };
    const auto a = project(0, 0), b = project(1, 0), c = project(0, 1), d = project(1, 1);
    if (std::min({a[2], b[2], c[2], d[2]}) <= 0.05) {
      return face;
    }
    const std::array<double, 9> m{b[0] - a[0], c[0] - a[0], a[0],        b[1] - a[1], c[1] - a[1],
                                  a[1],        b[2] - a[2], c[2] - a[2], a[2]};
    auto& inv = face.inverse;
    inv = {m[4] * m[8] - m[5] * m[7], m[2] * m[7] - m[1] * m[8], m[1] * m[5] - m[2] * m[4],
           m[5] * m[6] - m[3] * m[8], m[0] * m[8] - m[2] * m[6], m[2] * m[3] - m[0] * m[5],
           m[3] * m[7] - m[4] * m[6], m[1] * m[6] - m[0] * m[7], m[0] * m[4] - m[1] * m[3]};
    const double determinant = m[0] * inv[0] + m[1] * inv[3] + m[2] * inv[6];
    // Both sides are live. Only an edge-on face has no projectable area.
    if (std::abs(determinant) <= 1e-8) {
      return face;
    }
    for (double& value : inv) {
      value /= determinant;
    }
    face.depth = project(0.5, 0.5)[2];
    face.visible = true;
    return face;
  }
} // namespace umbriel
