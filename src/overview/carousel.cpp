#include "config/config.h"
#include "core/drag_threshold.h"
#include "overview/card.h"
#include "overview/output_presentation.h"
#include "overview/overview.h"
#include "overview/preview_hits.h"
#include "overview/workspace_background.h"
#include "scene/desktop_outputs.h"
#include "scene/effect_registry.h"
#include "view/view.h"
#include "wlr.h"
#include "workspace/workspace.h"
#include "workspace/workspace_group.h"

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
  void OutputPresentation::layoutCarousel(const PreviewMetrics& metrics, double progress) {
    const auto& settings = config().overview.carousel;
    const size_t count = m_rows.size();
    while (m_carouselRows.size() < count) {
      auto* tree = wlr_scene_tree_create(m_tree);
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
      m_carouselRows.push_back({.tree = tree, .content = content, .projectionBounds = bounds, .face = {}});
    }
    // Reconcile parents before deleting surplus faces: surviving windows can
    // acquire a smaller row index when an empty dynamic workspace disappears.
    for (size_t i = 0; i < count; ++i) {
      auto& background = m_rows[i];
      auto& row = m_carouselRows[i];
      row.sourceBox = metrics.outputBox;
      auto* tree = row.content;
      if (background->tree() != nullptr) {
        wlr_scene_node_reparent(&background->tree()->node, tree);
        wlr_scene_node_lower_to_bottom(&background->tree()->node);
      }
    }
    bool reparented = false;
    for (const auto& card : m_cards) {
      if (card->row() < count) {
        auto& row = m_carouselRows[card->row()];
        auto* parent = row.content;
        if (card->node()->parent != parent) {
          wlr_scene_node_reparent(card->node(), parent);
          reparented = true;
        }
        if (card->node()->enabled) {
          const auto& box = card->presentedBox();
          const int border =
              card->view().chrome().decoration().totalBorderWidth() + card->view().effectBindings().borderPadding();
          const int left = std::min(row.sourceBox.x, static_cast<int>(std::floor(box.x)) - border);
          const int top = std::min(
              row.sourceBox.y, static_cast<int>(std::floor(box.y)) - border - card->view().chrome().titleBarHeight()
          );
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
      for (const auto& card : m_cards) {
        wlr_scene_node_raise_to_top(card->node());
      }
    }
    while (m_carouselRows.size() > count) {
      wlr_scene_node_destroy(&m_carouselRows.back().tree->node);
      m_carouselRows.pop_back();
    }
    const auto& output = metrics.outputBox;
    std::array<double, 2> sceneSize{1, 1};
    for (auto& row : m_carouselRows) {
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
    backdrop.progress = backdrop.linear_progress = static_cast<float>(std::clamp(progress, 0.0, 1.0));
    backdrop.direction = 1;
    auto* sky = settings.backdrop ? m_context.scene.effects.carouselBackdropShader() : nullptr;
    if (sky != nullptr) {
      wlr_scene_node_set_enabled(&m_tint->node, true);
    }
    wlr_scene_node_set_animation(&m_tint->node, FX_SLOT_OVERVIEW, sky, sky != nullptr ? &backdrop : nullptr);

    for (size_t i = 0; i < count; ++i) {
      auto& row = m_carouselRows[i];
      const auto& source = row.sourceBox;
      const std::array<double, 4> viewport{
          static_cast<double>(source.x - output.x) / output.width,
          static_cast<double>(source.y - output.y) / output.height,
          static_cast<double>(source.width) / output.width,
          static_cast<double>(source.height) / output.height,
      };
      row.face = carouselFace(
          i, count, m_scroll.current(), progress, settings.scale, carouselZoom, carouselElevation, viewport, sceneSize,
          carouselPan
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
      m_rows[i]->layout(
          metrics,
          {
              .box =
                  {static_cast<double>(source.x), static_cast<double>(source.y), static_cast<double>(source.width),
                   static_cast<double>(source.height)},
              .radius = WorkspaceBackground::radiusAt(progress),
              .level = progress,
              .carousel = true,
          }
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
        wlr_scene_node_set_animation(
            &row.tree->node, FX_SLOT_OVERVIEW, m_context.scene.effects.carouselShader(), &parameters
        );
        wlr_scene_node_set_animation_output_clip(&row.tree->node, &metrics.outputBox);
        wlr_scene_node_set_animation_isolation(&row.tree->node, FX_SLOT_OVERVIEW, row.tree);
      } else {
        wlr_scene_node_set_animation(&row.tree->node, FX_SLOT_OVERVIEW, nullptr, nullptr);
        wlr_scene_node_set_enabled(&row.tree->node, false);
      }
    }
    // Convex prism faces do not intersect; far-to-near also handles the special
    // pair of orbiting planes. Picking traverses this exact order backwards.
    m_carouselOrder.resize(count);
    std::ranges::iota(m_carouselOrder, 0);
    std::ranges::stable_sort(m_carouselOrder, [&](size_t a, size_t b) {
      return m_carouselRows[a].face.depth > m_carouselRows[b].face.depth;
    });
    wlr_scene_node* previous = &m_tileShadows->node;
    for (size_t i : m_carouselOrder) {
      auto* node = &m_carouselRows[i].tree->node;
      wlr_scene_node_place_above(node, previous);
      previous = node;
    }
  }

  Workspace* OutputPresentation::carouselPoint(double& lx, double& ly) const {
    auto geometry = metrics(1.0);
    if (!geometry || group() == nullptr || !wlr_box_contains_point(&geometry->outputBox, lx, ly)) {
      return nullptr;
    }
    const auto& box = geometry->outputBox;
    for (size_t index : std::views::reverse(m_carouselOrder)) {
      const auto& row = m_carouselRows[index];
      if (!row.tree->node.enabled) {
        continue;
      }
      if (auto point = row.face.source((lx - box.x) / box.width, (ly - box.y) / box.height)) {
        lx = box.x + (*point)[0] * box.width;
        ly = box.y + (*point)[1] * box.height;
        return group()->workspaceAt(index);
      }
    }
    return nullptr;
  }

  void Overview::zoomCarousel(double delta, double lx, double ly) {
    if (!carousel() || !interactive()) {
      return;
    }
    m_navigation.cancel();
    if (auto* state = m_stage.on(m_context.scene.outputs.at(lx, ly))) {
      state->carouselZoom = std::clamp(state->carouselZoom * std::exp(-delta * 0.12), 0.25, 3.0);
      m_stage.layout();
    }
  }

  void Overview::handleCarouselButton(uint32_t button, bool pressed, double lx, double ly) {
    if (button != BTN_LEFT && button != BTN_MIDDLE && button != BTN_RIGHT) {
      return;
    }
    auto* state = m_stage.on(m_context.scene.outputs.at(lx, ly));
    if (pressed) {
      if (m_carouselPressButton != 0 || state == nullptr) {
        return;
      }
      m_carouselPressButton = button;
      m_pressX = lx;
      m_pressY = ly;
      m_carouselDragOutput = &state->output();
      m_carouselDragRow = state->scroll().current();
      m_carouselDragElevation = state->carouselElevation;
      m_carouselDragPan = state->carouselPan;
      if (auto* card = cardAt(m_stage, lx, ly)) {
        m_pressView = &card->view();
      }
      if (auto* close = closeButtonAt(m_stage, lx, ly)) {
        m_stage.pressClose(&close->view());
      }
      m_pressWorkspace = state->carouselPoint(lx, ly);
      return;
    }
    if (button != m_carouselPressButton) {
      return;
    }
    if (m_carouselDragging) {
      // Select the nearest workspace while retaining the angle left by the drag.
      auto* origin = m_stage.on(m_carouselDragOutput);
      if (button == BTN_LEFT && origin != nullptr && origin->group() != nullptr) {
        const double row = origin->scroll().current();
        auto* group = origin->group();
        group->select(group->workspaceAt(static_cast<size_t>(carouselIndex(row, group->workspaceCount()))));
        origin->scrollTo(row);
      }
      clearCarouselPress();
      m_stage.layout();
      return;
    }
    View* view = m_pressView;
    Workspace* workspace = m_pressWorkspace;
    View* close = m_stage.pressedClose();
    clearCarouselPress();
    if (button == BTN_RIGHT || state == nullptr) {
      return;
    }
    if (close != nullptr) {
      const auto* target = closeButtonAt(m_stage, lx, ly);
      if (target != nullptr && &target->view() == close) {
        close->role().close();
      }
      return;
    }
    const auto* card = cardAt(m_stage, lx, ly);
    const bool same = card != nullptr && &card->view() == view;
    if (button == BTN_MIDDLE) {
      if (same) {
        view->role().close();
      }
      return;
    }
    if (m_stage.holdsRow(workspace) && state->carouselPoint(lx, ly) == workspace) {
      land({.workspace = workspace, .focus = same ? view : workspace->focusedView()});
    }
  }

  void Overview::watchCarouselPointer(wlr_pointer* pointer, uint32_t button) {
    if (!carousel() || m_carouselPressButton != button || m_carouselPointer != nullptr) {
      return;
    }
    m_carouselPointer = pointer;
    m_carouselDeviceDestroy.notify = onCarouselDeviceDestroyed;
    wl_signal_add(&pointer->base.events.destroy, &m_carouselDeviceDestroy);
  }

  void Overview::onCarouselDeviceDestroyed(wl_listener* listener, void* /*data*/) {
    Overview* self;
    self = wl_container_of(listener, self, m_carouselDeviceDestroy);
    self->clearCarouselPress();
  }

  void Overview::clearCarouselPress() {
    if (m_carouselPointer != nullptr) {
      wl_list_remove(&m_carouselDeviceDestroy.link);
      m_carouselPointer = nullptr;
    }
    const bool wasDragging = std::exchange(m_carouselDragging, false);
    m_carouselPressButton = 0;
    m_carouselDragOutput = nullptr;
    if (wasDragging) {
      m_hooks.pointer.cursorChanged();
    }
    m_pressView = nullptr;
    m_pressWorkspace = nullptr;
    if (m_stage.pressedClose() != nullptr) {
      m_stage.pressClose(nullptr);
    }
  }

  void Overview::handleCarouselMotion(double lx, double ly) {
    if (m_carouselPressButton != BTN_LEFT && m_carouselPressButton != BTN_RIGHT) {
      return;
    }
    auto* state = m_stage.on(m_carouselDragOutput);
    auto metrics = state != nullptr ? state->metrics(1.0) : std::nullopt;
    if (!metrics) {
      return;
    }
    const double dx = lx - m_pressX, dy = ly - m_pressY;
    if (!m_carouselDragging) {
      if (dx * dx + dy * dy < kDragThreshold * kDragThreshold) {
        return;
      }
      m_carouselDragging = true;
      m_pressView = nullptr;
      m_pressWorkspace = nullptr;
      if (m_stage.pressedClose() != nullptr) {
        m_stage.pressClose(nullptr);
      }
      m_hooks.pointer.cursorChanged();
    }
    const auto& box = metrics->outputBox;
    if (m_carouselPressButton == BTN_RIGHT) {
      state->carouselPan = {m_carouselDragPan[0] + dx / box.width, m_carouselDragPan[1] + dy / box.height};
    } else {
      const auto count = state->rowCount();
      state->scrollTo(m_carouselDragRow - dx / box.width * static_cast<double>(count) / 2.0);
      const double limit = config().overview.carousel.maxElevation * std::numbers::pi / 180.0;
      // Keep tilt responsive regardless of output height or the configured cap.
      constexpr double radiansPerPixel = 0.4 * std::numbers::pi / 180.0;
      state->carouselElevation = std::clamp(m_carouselDragElevation - dy * radiansPerPixel, -limit, limit);
    }
    m_stage.layout();
  }
} // namespace umbriel
