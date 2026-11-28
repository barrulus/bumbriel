#include "scene/effect_registry.h"
#include "scene/ssd_frame.h"
#include "server/server.h"
#include "view/popup.h"
#include "view/view.h"
#include "wlr.h"
extern "C" {
#include <umbrielfx/render/effect.h>
}

namespace umbriel {
  void View::toggleCurvature() {
    const bool enabled = !curvatureEnabled();
    if (scheduledFullscreen()) {
      m_curvatureFullscreenOverride = enabled;
    } else {
      m_curvatureOverride = enabled;
    }
    updateCurvature(resolvedRules());
    scheduleFrame();
    m_server->scheduleIpcWindowsEvent();
  }

  void View::resetCurvature() {
    m_curvatureOverride.reset();
    m_curvatureFullscreenOverride.reset();
    updateCurvature(resolvedRules());
    scheduleFrame();
    m_server->scheduleIpcWindowsEvent();
  }

  void View::updateCurvature(const ResolvedWindowRule& rule) {
    const auto& settings = config().effects.curvature;
    const bool configured = m_curvatureOverride.value_or(rule.curved.value_or(settings.enabled));
    m_curvatureEnabled = scheduledFullscreen()
        ? m_curvatureFullscreenOverride.value_or(configured && rule.curvatureFullscreen.value_or(settings.fullscreen))
        : configured;
    const bool enabled = m_curvatureEnabled && effectRegistry().curvatureShader() != nullptr;
    const double now = static_cast<double>(m_server->animationClockMsec());
    const auto update = [&](AnimatedValue& value, double strength) {
      const double target = enabled ? strength : 0.0;
      const bool animate = m_mapped && config().animation.enabled && settings.durationMs > 0;
      if (value.target() == target && (animate || !value.animating())) {
        return;
      }
      if (animate) {
        value.tick(now);
        value.retarget(target, settings.durationMs, Easing::EaseInOutCubic);
        value.tick(now);
      } else {
        value.snap(target);
      }
      scheduleFrame();
    };
    update(m_curvatureHorizontal, rule.curvatureHorizontal.value_or(settings.horizontal));
    update(m_curvatureVertical, rule.curvatureVertical.value_or(settings.vertical));
  }

  void View::syncCurvature(wlr_scene_tree* target, bool ownTrees) {
    fx_curvature curve{};
    curve.horizontal = m_curvatureHorizontal.current();
    curve.vertical = m_curvatureVertical.current();
    if (ownTrees) {
      m_curvature.horizontal = curve.horizontal;
      m_curvature.vertical = curve.vertical;
      // Detach flat popups before measuring the window's capture canvas.
      for (Popup* popup : m_flatPopups) {
        popup->syncCurvature();
      }
    }
    const bool enabled = effectRegistry().curvatureShader() != nullptr
        && (curve.horizontal != 0 || curve.vertical != 0)
        && wlr_scene_node_effect_bounds(&target->node, &curve.box);
    if (enabled) {
      fx_animation_parameters parameters{};
      parameters.progress = parameters.linear_progress = 1.0F;
      parameters.direction = 1.0F;
      auto* strength = fx_parameters_add_uniform(&parameters, "umbriel_curvature", FX_UNIFORM_VEC2, 1);
      strength->floats[0] = static_cast<float>(curve.horizontal);
      strength->floats[1] = static_cast<float>(curve.vertical);
      // Capture slots share the largest expanded canvas on this node. Keep
      // the curve anchored to the original window even during drag physics.
      const int expand = wlr_scene_node_animation_expand(&target->node);
      auto* domain = fx_parameters_add_uniform(&parameters, "umbriel_curve_box", FX_UNIFORM_VEC4, 1);
      domain->floats[0] = static_cast<float>(expand) / (curve.box.width + 2 * expand);
      domain->floats[1] = static_cast<float>(expand) / (curve.box.height + 2 * expand);
      domain->floats[2] = static_cast<float>(curve.box.width) / (curve.box.width + 2 * expand);
      domain->floats[3] = static_cast<float>(curve.box.height) / (curve.box.height + 2 * expand);
      wlr_scene_node_set_animation(&target->node, FX_SLOT_CURVATURE, effectRegistry().curvatureShader(), &parameters);
    } else {
      curve = {};
      wlr_scene_node_set_animation(&target->node, FX_SLOT_CURVATURE, nullptr, nullptr);
    }
    if (ownTrees) {
      m_curvature = curve;
      wlr_scene_node_set_input_curvature(&target->node, enabled ? &curve : nullptr);
      if (m_ssdFrame) {
        m_ssdFrame->setInputCurvature(enabled ? &curve : nullptr, target->node.x, target->node.y);
      }
      for (Popup* popup : m_flatPopups) {
        popup->syncCurvature();
      }
    }
  }

  void View::registerFlatPopup(Popup* popup) { m_flatPopups.push_back(popup); }
  void View::unregisterFlatPopup(Popup* popup) { std::erase(m_flatPopups, popup); }
} // namespace umbriel
