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
      state.carouselRows.push_back({.tree = tree, .face = {}});
    }
    // Reconcile parents before deleting surplus faces: surviving windows can
    // acquire a smaller row index when an empty dynamic workspace disappears.
    for (size_t i = 0; i < count; ++i) {
      auto& background = state.workspaceBackgrounds[i];
      auto* tree = state.carouselRows[i].tree;
      wlr_scene_tree_set_clip(tree, &metrics.outputBox);
      if (background.tree != nullptr) {
        wlr_scene_node_reparent(&background.tree->node, tree);
        wlr_scene_node_lower_to_bottom(&background.tree->node);
      }
    }
    bool reparented = false;
    for (const auto& card : state.cards) {
      if (card->workspaceIndex < count) {
        auto* parent = state.carouselRows[card->workspaceIndex].tree;
        if (card->tree->node.parent != parent) {
          wlr_scene_node_reparent(&card->tree->node, parent);
          reparented = true;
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
    fx_animation_parameters backdrop{};
    backdrop.progress = backdrop.linear_progress = static_cast<float>(std::clamp(m_progress, 0.0, 1.0));
    backdrop.direction = 1;
    auto* sky = settings.backdrop ? effectRegistry().carouselBackdropShader() : nullptr;
    wlr_scene_node_set_animation(
        &state.backgroundTint->node, FX_SLOT_OVERVIEW, sky, sky != nullptr ? &backdrop : nullptr
    );

    for (size_t i = 0; i < count; ++i) {
      auto& row = state.carouselRows[i];
      row.face = carouselFace(
          i, count, state.rowScroll.current(), m_progress, settings.scale, state.carouselZoom, state.carouselElevation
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
    if (button != BTN_LEFT && button != BTN_MIDDLE) {
      return true;
    }
    if (pressed) {
      if (m_carouselPressButton != 0) {
        return true;
      }
      m_carouselPressButton = button;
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
    m_carouselPressButton = 0;
    Card* card = std::exchange(m_pressCard, nullptr);
    Workspace* workspace = std::exchange(m_pressWorkspace, nullptr);
    View* close = std::exchange(m_closePressView, nullptr);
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
} // namespace umbriel
