#ifndef UMBRIELFX_CURVATURE_H
#define UMBRIELFX_CURVATURE_H

#include <math.h>
#include <wlr/util/box.h>

// Display -> source, in logical pixels. Strengths are bounded to [0, .35],
// where the map is one-to-one throughout the window and its resize margin.
struct fx_curvature {
  struct wlr_box box;
  double horizontal, vertical;
};

static inline void fx_curvature_to_source(const struct fx_curvature* c, double* x, double* y) {
  if (c->box.width <= 0 || c->box.height <= 0) {
    return;
  }
  double px = 2.0 * (*x - c->box.x) / c->box.width - 1.0;
  double py = 2.0 * (*y - c->box.y) / c->box.height - 1.0;
  *x = c->box.x + (px * (1.0 + c->horizontal * py * py) + 1.0) * c->box.width / 2.0;
  *y = c->box.y + (py * (1.0 + c->vertical * px * px) + 1.0) * c->box.height / 2.0;
}

// Source -> display for popup anchors. Newton solves the same map the shader
// and pointer use; it does not approximate it with a different curve.
static inline void fx_curvature_to_display(const struct fx_curvature* c, double* x, double* y) {
  if (c->box.width <= 0 || c->box.height <= 0) {
    return;
  }
  double qx = 2.0 * (*x - c->box.x) / c->box.width - 1.0;
  double qy = 2.0 * (*y - c->box.y) / c->box.height - 1.0;
  double px = qx, py = qy;
  for (int i = 0; i < 12; ++i) {
    double a = 1.0 + c->horizontal * py * py;
    double b = 2.0 * c->horizontal * px * py;
    double d = 1.0 + c->vertical * px * px;
    double e = 2.0 * c->vertical * px * py;
    double dx = px * a - qx, dy = py * d - qy;
    double det = a * d - b * e;
    if (fabs(det) < 1e-9) {
      break;
    }
    px -= (d * dx - b * dy) / det;
    py -= (a * dy - e * dx) / det;
  }
  *x = c->box.x + (px + 1.0) * c->box.width / 2.0;
  *y = c->box.y + (py + 1.0) * c->box.height / 2.0;
}
#endif
