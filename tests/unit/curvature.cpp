#include "check.h"
#include "wlr.h"

#include <cmath>
#include <umbrielfx/render/curvature.h>

UMBRIEL_TEST(roundTripAcrossStrengthsAndWindowSizes) {
  for (const auto box : {wlr_box{-4, -32, 808, 636}, wlr_box{0, 0, 120, 1800}, wlr_box{-20, 10, 2048, 128}}) {
    for (double horizontal : {0.0, 0.12, 0.35}) {
      for (double vertical : {0.0, 0.08, 0.35}) {
        const fx_curvature curve{box, horizontal, vertical};
        for (int row = 0; row <= 20; ++row) {
          for (int col = 0; col <= 20; ++col) {
            const double originalX = box.x + box.width * col / 20.0;
            const double originalY = box.y + box.height * row / 20.0;
            double x = originalX, y = originalY;
            fx_curvature_to_display(&curve, &x, &y);
            CHECK(x >= box.x - 1e-6 && x <= box.x + box.width + 1e-6);
            CHECK(y >= box.y - 1e-6 && y <= box.y + box.height + 1e-6);
            fx_curvature_to_source(&curve, &x, &y);
            CHECK(std::abs(x - originalX) < 1e-6);
            CHECK(std::abs(y - originalY) < 1e-6);
          }
        }
      }
    }
  }
}

UMBRIEL_TEST(hitTestingUsesCurvedShapeAndFallsThroughCorners) {
  auto* scene = wlr_scene_create();
  const float blue[4]{0, 0, 1, 1};
  auto* behind = wlr_scene_rect_create(&scene->tree, 1000, 800, blue);
  auto* curved = wlr_scene_tree_create(&scene->tree);
  wlr_scene_node_set_position(&curved->node, 100, 100);
  auto* content = wlr_scene_rect_create(curved, 800, 600, blue);
  const fx_curvature curve{{0, 0, 800, 600}, 0.35, 0.35};
  wlr_scene_node_set_input_curvature(&curved->node, &curve);
  double x = 0, y = 0;
  CHECK(wlr_scene_node_at(&scene->tree.node, 101, 101, &x, &y) == &behind->node);
  CHECK(wlr_scene_node_at(&scene->tree.node, 500, 400, &x, &y) == &content->node);
  CHECK(std::abs(x - 400) < 1e-6 && std::abs(y - 300) < 1e-6);
  double px = 60, py = 40;
  fx_curvature_to_display(&curve, &px, &py);
  CHECK(wlr_scene_node_at(&scene->tree.node, 100 + px, 100 + py, &x, &y) == &content->node);
  CHECK(std::abs(x - 60) < 1e-6 && std::abs(y - 40) < 1e-6);
  // Surface-local mapping for an implicit grab must use precisely the same transform.
  CHECK(wlr_scene_node_to_local(&content->node, 100 + px, 100 + py, &x, &y));
  CHECK(std::abs(x - 60) < 1e-6 && std::abs(y - 40) < 1e-6);
  wlr_scene_node_from_local(&content->node, x, y, &x, &y);
  CHECK(std::abs(x - 100 - px) < 1e-6 && std::abs(y - 100 - py) < 1e-6);
  // A flat popup above the curved window retains its rectangular input region.
  auto* popup = wlr_scene_rect_create(&scene->tree, 200, 100, blue);
  wlr_scene_node_set_position(&popup->node, 101, 101);
  CHECK(wlr_scene_node_at(&scene->tree.node, 102, 102, &x, &y) == &popup->node);
  CHECK_EQ(x, 1);
  CHECK_EQ(y, 1);
  wlr_scene_node_set_enabled(&popup->node, false);
  wlr_scene_node_set_input_curvature(&curved->node, nullptr);
  CHECK(wlr_scene_node_at(&scene->tree.node, 101, 101, &x, &y) == &content->node);
  wlr_scene_node_destroy(&scene->tree.node);
}

UMBRIEL_TEST(ancestorClipAndExclusionStillOwnCurvedInput) {
  auto* scene = wlr_scene_create();
  auto* clipped = wlr_scene_tree_create(&scene->tree);
  auto* curved = wlr_scene_tree_create(clipped);
  const float color[4]{1, 1, 1, 1};
  auto* content = wlr_scene_rect_create(curved, 800, 600, color);
  const fx_curvature curve{{0, 0, 800, 600}, .12, .08};
  wlr_scene_node_set_input_curvature(&curved->node, &curve);
  const wlr_box clip{0, 0, 400, 600};
  wlr_scene_tree_set_clip(clipped, &clip);
  double x = 0, y = 0;
  CHECK(wlr_scene_node_at(&scene->tree.node, 200, 300, &x, &y) == &content->node);
  CHECK(wlr_scene_node_at(&scene->tree.node, 600, 300, &x, &y) == nullptr);
  CHECK(wlr_scene_node_at(&curved->node, 600, 300, &x, &y) == nullptr);
  CHECK(wlr_scene_node_to_local(&content->node, 600, 300, &x, &y));
  CHECK(wlr_scene_node_at_excluding(&scene->tree.node, 200, 300, &x, &y, &curved->node) == nullptr);
  CHECK(wlr_scene_node_at_excluding(&curved->node, 200, 300, &x, &y, &clipped->node) == nullptr);
  CHECK(wlr_scene_node_set_input_transparent(&clipped->node, true));
  CHECK(wlr_scene_node_at(&scene->tree.node, 200, 300, &x, &y) == nullptr);
  CHECK(wlr_scene_node_at(&curved->node, 200, 300, &x, &y) == nullptr);
  CHECK(wlr_scene_node_set_input_transparent(&clipped->node, false));
  CHECK(wlr_scene_node_at(&scene->tree.node, 200, 300, &x, &y) == &content->node);
  CHECK(wlr_scene_node_at(&curved->node, 200, 300, &x, &y) == &content->node);
  wlr_scene_node_destroy(&scene->tree.node);
}

int main() { return RUN_TESTS(); }
