#include "check.h"
#include "overview/carousel_geometry.h"

#include <cmath>
#include <numbers>

using namespace umbriel;

UMBRIEL_TEST(carouselNativeLandingIsIdentityForEveryWorkspace) {
  for (size_t count : {1U, 2U, 3U, 8U, 64U}) {
    for (size_t index = 0; index < count; ++index) {
      const auto face = carouselFace(index, count, index, 0, 0.65, 3, 0.6, {0, 0, 1, 1}, {1, 1}, {0.3, -0.2});
      CHECK(face.visible);
      for (const auto uv : {std::array{0.1, 0.2}, std::array{0.5, 0.5}, std::array{0.9, 0.8}}) {
        const auto source = face.source(uv[0], uv[1]);
        CHECK(source.has_value());
        CHECK(std::abs((*source)[0] - uv[0]) < 1e-8);
        CHECK(std::abs((*source)[1] - uv[1]) < 1e-8);
      }
    }
  }
}

UMBRIEL_TEST(carouselPickingFollowsTiltAndRejectsBackdrop) {
  const auto flat = carouselFace(0, 4, 0, 1, 0.65, 1, 0);
  CHECK(flat.source(0.5, 0.5).has_value());
  CHECK(!flat.source(0.05, 0.5).has_value());
  CHECK(!flat.source(0.5, 0.05).has_value());
  const auto tilted = carouselFace(0, 4, 0, 1, 0.65, 1, 0.5);
  CHECK(tilted.visible);
  CHECK(tilted.source(0.5, 0.5).has_value());
  const auto a = flat.source(0.6, 0.6), b = tilted.source(0.6, 0.6);
  CHECK(a.has_value() && b.has_value());
  CHECK(std::abs((*a)[1] - (*b)[1]) > 0.01);
  const auto panned = carouselFace(0, 4, 0, 1, 0.65, 1, 0.5, {0, 0, 1, 1}, {1, 1}, {0.2, -0.1});
  const auto moved = panned.source(0.8, 0.5);
  CHECK(moved.has_value());
  CHECK(std::abs((*moved)[0] - (*b)[0]) < 1e-8);
  CHECK(std::abs((*moved)[1] - (*b)[1]) < 1e-8);
  const auto back = carouselFace(2, 4, 0, 1, 0.65, 1, 0);
  CHECK(back.visible);
  CHECK(back.source(0.5, 0.5).has_value());
}

UMBRIEL_TEST(carouselWideWorkspaceFitsAndPicksBeyondTheMonitorViewport) {
  const std::array<double, 4> viewport{-1, 0, 4, 1};
  const auto face = carouselFace(0, 4, 0, 1, 0.65, 1, 0, viewport, {4, 1});
  const auto left = face.source(0.2, 0.5), right = face.source(0.8, 0.5);
  CHECK(left.has_value() && right.has_value());
  CHECK((*left)[0] < 0);
  CHECK((*right)[0] > 1);
  CHECK(!face.source(0.1, 0.5).has_value());
  const auto native = carouselFace(0, 4, 0, 0, 0.65, 3, 0.6, viewport, {4, 1});
  const auto point = native.source(0.3, 0.7);
  CHECK(point.has_value());
  CHECK(std::abs((*point)[0] - 0.3) < 1e-8);
  CHECK(std::abs((*point)[1] - 0.7) < 1e-8);
  const auto tall = carouselFace(0, 4, 0, 1, 0.65, 1, 0, {0, -1, 1, 4}, {1, 4});
  const auto bottom = tall.source(0.5, 0.8);
  CHECK(bottom.has_value());
  CHECK((*bottom)[1] > 1);
}

UMBRIEL_TEST(carouselWrapsWithoutTakingTheLongWayAround) {
  CHECK_EQ(carouselIndex(-1, 5), 4);
  CHECK_EQ(carouselIndex(5, 5), 0);
  CHECK_EQ(carouselIndex(-11, 5), 4);
  CHECK_EQ(carouselIndex(100, 1), 0);
  CHECK_EQ(carouselIndex(100, 0), 0);
  CHECK_EQ(carouselNearest(0, 4.8, 5), 5.0);
  CHECK_EQ(carouselNearest(4, -0.2, 5), -1.0);
  const auto a = carouselFace(0, 5, 0.3, 1, 0.65, 1, 0.2);
  const auto b = carouselFace(0, 5, 5.3, 1, 0.65, 1, 0.2);
  CHECK(a.visible && b.visible);
  for (size_t i = 0; i < a.inverse.size(); ++i) {
    CHECK(std::abs(a.inverse[i] - b.inverse[i]) < 1e-8);
  }
}

UMBRIEL_TEST(carouselPairRemainsPickableHalfwayBetweenWorkspaces) {
  for (double zoom : {0.25, 1.0, 3.0}) {
    const auto a = carouselFace(0, 2, 0.5, 1, 0.65, zoom, 0);
    const auto b = carouselFace(1, 2, 0.5, 1, 0.65, zoom, 0);
    CHECK(a.visible && b.visible);
    for (double v : a.inverse) {
      CHECK(std::isfinite(v));
    }
    for (double v : b.inverse) {
      CHECK(std::isfinite(v));
    }
  }
}

UMBRIEL_TEST(carouselEqualFacesLeaveAGapBetweenTheirEdges) {
  for (size_t count : {3U, 4U, 8U}) {
    const auto left = carouselFace(0, count, 0.5, 1, 0.65, 1, 0);
    const auto right = carouselFace(1, count, 0.5, 1, 0.65, 1, 0);
    CHECK(left.visible && right.visible);
    CHECK(!left.source(0.5, 0.5).has_value());
    CHECK(!right.source(0.5, 0.5).has_value());
  }
}

int main() { return RUN_TESTS(); }
