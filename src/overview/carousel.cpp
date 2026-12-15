#include "output/output.h"
#include "overview/overview.h"
#include "scene/effect_registry.h"
#include "view/view.h"
#include "wlr.h"
#include "workspace/workspace.h"

#include <algorithm>
#include <cmath>
#include <linux/input-event-codes.h>
#include <numeric>
#include <ranges>
#include <utility>

extern "C" {
#include <umbrielfx/render/effect.h>
}

namespace umbriel {
  void Overview::layoutCarousel(OutputState& state, const PreviewMetrics& metrics) {
    const auto& settings = config().overview.carousel;
    const size_t count = state.workspaceBackgrounds.size();
    while (state.carouselRows.size() < count) {
      auto* tree = wlr_scene_tree_create(state.tree);
      if (tree == nullptr) {
        return;
      }
      auto* content = wlr_scene_tree_create(tree);
      if (content == nullptr) {
        wlr_scene_node_destroy(&tree->node);
        return;
      }
      const std::array<float, 4> transparent{};
      auto* bounds = wlr_scene_rect_create(tree, 1, 1, transparent.data());
      if (bounds == nullptr) {
        wlr_scene_node_destroy(&tree->node);
        return;
      }
      state.carouselRows.push_back({.tree = tree, .content = content, .projectionBounds = bounds, .face = {}});
    }
    // Reconcile parents before deleting surplus faces: surviving windows can
    // acquire a smaller row index when an empty dynamic workspace disappears.
    for (size_t i = 0; i < count; ++i) {
      auto& background = state.workspaceBackgrounds[i];
      auto& row = state.carouselRows[i];
      row.sourceBox = metrics.outputBox;
      auto* tree = row.content;
      if (background.tree != nullptr) {
        wlr_scene_node_reparent(&background.tree->node, tree);
        wlr_scene_node_lower_to_bottom(&background.tree->node);
      }
    }
    bool reparented = false;
    for (const auto& card : state.cards) {
      if (card->workspaceIndex < count) {
        auto& row = state.carouselRows[card->workspaceIndex];
        auto* parent = row.content;
        if (card->tree->node.parent != parent) {
          wlr_scene_node_reparent(&card->tree->node, parent);
          reparented = true;
        }
        if (card->tree->node.enabled) {
          const auto& box = card->presentedBox;
          const int border = card->view->decorationBorderWidth()
              + card->view->decorationOuterBorderWidth()
              + card->view->borderEffectPadding();
          const int left = std::min(row.sourceBox.x, static_cast<int>(std::floor(box.x)) - border);
          const int top =
              std::min(row.sourceBox.y, static_cast<int>(std::floor(box.y)) - border - card->view->titleBarHeight());
          const int right =
              std::max(row.sourceBox.x + row.sourceBox.width, static_cast<int>(std::ceil(box.x + box.width)) + border);
          const int bottom = std::max(
              row.sourceBox.y + row.sourceBox.height, static_cast<int>(std::ceil(box.y + box.height)) + border
          );
          row.sourceBox = {left, top, right - left, bottom - top};
        }
      }
    }
    // Focus changes use restackCards; only a changed row parent needs repair here.
    if (reparented) {
      for (const auto& card : state.cards) {
        wlr_scene_node_raise_to_top(&card->tree->node);
      }
    }
    while (state.carouselRows.size() > count) {
      wlr_scene_node_destroy(&state.carouselRows.back().tree->node);
      state.carouselRows.pop_back();
    }
    const auto& output = metrics.outputBox;
    const double progress = std::clamp(m_progress, 0.0, 1.0);
    std::array<double, 2> sceneSize{1, 1};
    for (auto& row : state.carouselRows) {
      // Reveal off-screen columns continuously. Returning to the desktop restores
      // native-resolution capture instead of upscaling the full-workspace image.
      auto& source = row.sourceBox;
      source = {
          static_cast<int>(
              std::floor(std::lerp(static_cast<double>(output.x), static_cast<double>(source.x), progress))
          ),
          static_cast<int>(
              std::floor(std::lerp(static_cast<double>(output.y), static_cast<double>(source.y), progress))
          ),
          static_cast<int>(
              std::ceil(std::lerp(static_cast<double>(output.width), static_cast<double>(source.width), progress))
          ),
          static_cast<int>(
              std::ceil(std::lerp(static_cast<double>(output.height), static_cast<double>(source.height), progress))
          ),
      };
      sceneSize[0] = std::max(sceneSize[0], static_cast<double>(source.width) / output.width);
      sceneSize[1] = std::max(sceneSize[1], static_cast<double>(source.height) / output.height);
    }
    fx_animation_parameters backdrop{};
    backdrop.progress = backdrop.linear_progress = static_cast<float>(std::clamp(m_progress, 0.0, 1.0));
    backdrop.direction = 1;
    auto* sky = settings.backdrop ? effectRegistry().carouselBackdropShader() : nullptr;
    wlr_scene_node_set_animation(
        &state.backgroundTint->node, FX_SLOT_OVERVIEW, sky, sky != nullptr ? &backdrop : nullptr
    );

    for (size_t i = 0; i < count; ++i) {
      auto& row = state.carouselRows[i];
      const auto& source = row.sourceBox;
      const std::array<double, 4> viewport{
          static_cast<double>(source.x - output.x) / output.width,
          static_cast<double>(source.y - output.y) / output.height,
          static_cast<double>(source.width) / output.width,
          static_cast<double>(source.height) / output.height,
      };
      row.face = carouselFace(
          i, count, state.rowScroll.current(), m_progress, settings.scale, state.carouselZoom, state.carouselElevation,
          viewport, sceneSize, state.carouselPan
      );
      // The shader's destination must cover the output, not just the packed
      // source strip. Otherwise zoom and tilt are clipped to that strip's bounds.
      wlr_scene_node_set_position(&row.projectionBounds->node, output.x, output.y);
      wlr_scene_rect_set_size(row.projectionBounds, output.width, output.height);
      // The effects compositor captures inside the output. Pack all source content
      // into that capture first; the projection then places its full workspace face.
      const double captureScale = std::min(1.0 / viewport[2], 1.0 / viewport[3]);
      const wlr_fbox captured{
          output.x + (output.width - source.width * captureScale) / 2,
          output.y + (output.height - source.height * captureScale) / 2,
          source.width * captureScale,
          source.height * captureScale,
      };
      (void)wlr_scene_node_set_fractional_transform(
          &row.content->node, captured.x - source.x * captureScale, captured.y - source.y * captureScale, captureScale,
          captureScale
      );
      wlr_scene_tree_set_clip(row.content, &source);
      // Keep wallpaper at native size/origin and extend its fill behind the extra columns.
      layoutBackgroundRow(
          state.workspaceBackgrounds[i], metrics, source, 1.0, output.x - source.x, output.y - source.y,
          workspaceBackgroundRadius(), false
      );
      wlr_scene_node_set_enabled(&row.tree->node, row.face.visible);
      wlr_box bounds{};
      if (row.face.visible
          && wlr_scene_node_effect_bounds(&row.tree->node, &bounds)
          && bounds.width > 0
          && bounds.height > 0) {
        fx_animation_parameters parameters{};
        parameters.progress = parameters.linear_progress = 1;
        parameters.direction = 1;
        auto* inverse = fx_parameters_add_uniform(&parameters, "carousel_inverse", FX_UNIFORM_VEC3, 3);
        for (size_t j = 0; j < row.face.inverse.size(); ++j) {
          inverse->floats[j] = static_cast<float>(row.face.inverse[j]);
        }
        auto* domain = fx_parameters_add_uniform(&parameters, "carousel_domain", FX_UNIFORM_VEC4, 1);
        domain->floats[0] = static_cast<float>(metrics.outputBox.x - bounds.x) / bounds.width;
        domain->floats[1] = static_cast<float>(metrics.outputBox.y - bounds.y) / bounds.height;
        domain->floats[2] = static_cast<float>(metrics.outputBox.width) / bounds.width;
        domain->floats[3] = static_cast<float>(metrics.outputBox.height) / bounds.height;
        auto* sampling = fx_parameters_add_uniform(&parameters, "carousel_source", FX_UNIFORM_VEC4, 1);
        sampling->floats[0] = static_cast<float>(captured.x - bounds.x) / bounds.width;
        sampling->floats[1] = static_cast<float>(captured.y - bounds.y) / bounds.height;
        sampling->floats[2] = static_cast<float>(captured.width) / bounds.width;
        sampling->floats[3] = static_cast<float>(captured.height) / bounds.height;
        wlr_scene_node_set_animation(&row.tree->node, FX_SLOT_OVERVIEW, effectRegistry().carouselShader(), &parameters);
        wlr_scene_node_set_animation_output_clip(&row.tree->node, &metrics.outputBox);
        wlr_scene_node_set_animation_isolation(&row.tree->node, FX_SLOT_OVERVIEW, row.tree);
      } else {
        wlr_scene_node_set_animation(&row.tree->node, FX_SLOT_OVERVIEW, nullptr, nullptr);
        wlr_scene_node_set_enabled(&row.tree->node, false);
      }
    }
    // Convex prism faces do not intersect; far-to-near also handles the special
    // pair of orbiting planes. Picking traverses this exact order backwards.
    state.carouselOrder.resize(count);
    std::ranges::iota(state.carouselOrder, 0);
    std::ranges::stable_sort(state.carouselOrder, [&](size_t a, size_t b) {
      return state.carouselRows[a].face.depth > state.carouselRows[b].face.depth;
    });
    wlr_scene_node* previous = &state.tileShadows->node;
    for (size_t i : state.carouselOrder) {
      auto* node = &state.carouselRows[i].tree->node;
      wlr_scene_node_place_above(node, previous);
      previous = node;
    }
  }

  Workspace* Overview::carouselPoint(double& lx, double& ly, OutputState** owner) {
    for (const auto& state : m_outputs) {
      PreviewMetrics metrics{};
      if (!previewMetrics(*state, *m_server, 1.0, metrics)) {
        continue;
      }
      const auto& box = metrics.outputBox;
      if (lx < box.x || ly < box.y || lx >= box.x + box.width || ly >= box.y + box.height) {
        continue;
      }
      auto* group = state->output->workspaceGroup();
      if (group == nullptr) {
        continue;
      }
      for (size_t index : std::views::reverse(state->carouselOrder)) {
        const auto& row = state->carouselRows[index];
        if (!row.tree->node.enabled) {
          continue;
        }
        if (const auto point = row.face.source((lx - box.x) / box.width, (ly - box.y) / box.height)) {
          lx = box.x + (*point)[0] * box.width;
          ly = box.y + (*point)[1] * box.height;
          if (owner != nullptr) {
            *owner = state.get();
          }
          return group->workspaceAt(index);
        }
      }
    }
    return nullptr;
  }

  void Overview::zoomCarousel(double delta, double lx, double ly) {
    if (!m_carousel || !interactive()) {
      return;
    }
    cancelNavigation();
    for (const auto& state : m_outputs) {
      PreviewMetrics metrics{};
      if (!previewMetrics(*state, *m_server, 1.0, metrics)) {
        continue;
      }
      const auto& box = metrics.outputBox;
      if (lx < box.x || ly < box.y || lx >= box.x + box.width || ly >= box.y + box.height) {
        continue;
      }
      state->carouselZoom = std::clamp(state->carouselZoom * std::exp(-delta * 0.12), 0.25, 3.0);
      applyProgress();
      return;
    }
  }

  bool Overview::handleCarouselButton(uint32_t button, bool pressed, double lx, double ly) {
    if (!interactive()) {
      return true;
    }
    if (pressed) {
      cancelNavigation();
    }
    if (button != BTN_LEFT && button != BTN_MIDDLE && button != BTN_RIGHT) {
      return true;
    }
    if (pressed) {
      if (m_carouselPressButton != 0) {
        return true;
      }
      m_carouselPressButton = button;
      m_pressX = lx;
      m_pressY = ly;
      for (const auto& state : m_outputs) {
        PreviewMetrics metrics{};
        if (previewMetrics(*state, *m_server, 1.0, metrics) && wlr_box_contains_point(&metrics.outputBox, lx, ly)) {
          m_carouselDragOutput = state->output;
          m_carouselDragRow = state->rowScroll.current();
          m_carouselDragElevation = state->carouselElevation;
          m_carouselDragPan = state->carouselPan;
          break;
        }
      }
      m_pressCard = cardAt(lx, ly);
      if (const auto* close = closeButtonAt(lx, ly)) {
        m_closePressView = close->view;
      }
      m_pressWorkspace = carouselPoint(lx, ly);
      return true;
    }
    if (button != m_carouselPressButton) {
      return true;
    }
    if (m_carouselDragging) {
      // Select the nearest workspace without snapping the camera away from the
      // angle the user left it at. Enter/closing still settles onto that face.
      if (button == BTN_LEFT) {
        if (auto* state = stateFor(m_carouselDragOutput)) {
          const double row = state->rowScroll.current();
          auto* group = state->output->workspaceGroup();
          group->select(group->workspaceAt(static_cast<size_t>(carouselIndex(row, group->workspaceCount()))));
          state->rowScroll.snap(row);
        }
      }
      clearCarouselPress();
      applyProgress();
      return true;
    }
    Card* card = std::exchange(m_pressCard, nullptr);
    Workspace* workspace = std::exchange(m_pressWorkspace, nullptr);
    View* close = std::exchange(m_closePressView, nullptr);
    clearCarouselPress();
    if (button == BTN_RIGHT) {
      return true;
    }
    if (close != nullptr) {
      const auto* target = closeButtonAt(lx, ly);
      if (target != nullptr && target->view == close) {
        close->requestClose();
      }
      return true;
    }
    if (button == BTN_MIDDLE) {
      if (card != nullptr && cardAt(lx, ly) == card) {
        card->view->requestClose();
      }
      return true;
    }
    if (!workspaceRowAlive(workspace)) {
      return true;
    }
    double x = lx, y = ly;
    if (carouselPoint(x, y) != workspace) {
      return true;
    }
    if (card != nullptr && cardAt(lx, ly) == card) {
      closeToWorkspace(workspace, card->view);
    } else {
      closeToWorkspace(workspace, workspace->focusedView());
    }
    return true;
  }

  void Overview::handleCarouselMotion(double lx, double ly) {
    if (m_carouselPressButton != BTN_LEFT && m_carouselPressButton != BTN_RIGHT) {
      return;
    }
    auto* state = stateFor(m_carouselDragOutput);
    PreviewMetrics metrics{};
    if (state == nullptr || !previewMetrics(*state, *m_server, 1.0, metrics)) {
      return;
    }
    const double dx = lx - m_pressX, dy = ly - m_pressY;
    if (!m_carouselDragging) {
      if (dx * dx + dy * dy < kDragThreshold * kDragThreshold) {
        return;
      }
      m_carouselDragging = true;
      m_pressCard = nullptr;
      m_pressWorkspace = nullptr;
      m_closePressView = nullptr;
    }
    const auto& box = metrics.outputBox;
    if (m_carouselPressButton == BTN_RIGHT) {
      state->carouselPan = {m_carouselDragPan[0] + dx / box.width, m_carouselDragPan[1] + dy / box.height};
    } else {
      const auto count = state->workspaceBackgrounds.size();
      state->rowScroll.snap(m_carouselDragRow - dx / box.width * static_cast<double>(count) / 2.0);
      const double limit = config().overview.carousel.maxElevation * std::numbers::pi / 180.0;
      // Keep tilt responsive regardless of output height or the configured cap.
      constexpr double radiansPerPixel = 0.4 * std::numbers::pi / 180.0;
      state->carouselElevation = std::clamp(m_carouselDragElevation - dy * radiansPerPixel, -limit, limit);
    }
    applyProgress();
  }
} // namespace umbriel
