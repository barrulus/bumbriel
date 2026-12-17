#include "view/effects.h"

#include "config/config.h"
#include "scene/effect_registry.h"

#include <algorithm>

extern "C" {
#include <umbrielfx/render/effect.h>
}

// clang-format off
#include "wlr.h"
// clang-format on

namespace umbriel {

  void clearWindowEffectSlots(wlr_scene_node* node) {
    if (node != nullptr) {
      wlr_scene_node_set_animation(node, FX_SLOT_WINDOW, nullptr, nullptr);
      wlr_scene_node_set_animation(node, FX_SLOT_OVERLAY, nullptr, nullptr);
    }
  }

  void ViewEffects::resetSlots() {
    m_borderSlot = {};
    m_windowSlot = {};
    m_frame.clear();
    m_border.clear();
    m_window.clear();
    m_backdrop.clear();
    m_overlay = false;
  }

  void ViewEffects::syncNames(const Effects& effects, std::string_view backdrop) {
    if (backdrop == kEffectOff) {
      backdrop = {};
    }
    if (m_backdrop != backdrop && !m_backdrop.empty()) {
      detach();
    }
    m_backdrop = backdrop;
    m_border = m_borderSlot.effectiveName();
    m_window = m_windowSlot.effectiveName();
    const EffectPreset* border = m_border.empty() ? nullptr : findEffectPreset(effects, m_border);
    m_overlay = border != nullptr && !border->overlay.empty();
  }

  int ViewEffects::borderPadding() const {
    if (m_border.empty()) {
      return 0;
    }
    const EffectRegistry& registry = effectRegistry();
    return borderPresetPadding(
        registry.presetConfig(m_border), registry.preset(m_border, EffectKind::Border) != nullptr
    );
  }

  void ViewEffects::track(const void* owner) {
    if (std::ranges::find(m_owners, owner) == m_owners.end()) {
      m_owners.push_back(owner);
    }
  }

  void ViewEffects::untrack(const void* owner) {
    if (owner == nullptr || std::erase(m_owners, owner) == 0) {
      return;
    }
    effectRegistry().removeInstance(owner);
  }

  void ViewEffects::apply(const ApplyInput& input) {
    EffectRegistry& registry = effectRegistry();
    const bool gateOpen = input.border != nullptr && !m_border.empty() && borderEffectApplies(input.gate);
    fx_effect_shader* shader = gateOpen ? registry.preset(m_border, EffectKind::Border) : nullptr;
    const EffectPreset* preset = shader != nullptr ? registry.presetConfig(m_border) : nullptr;
    const bool advancing = preset != nullptr && preset->animated && preset->speed > 0.0F;
    const float seconds = advancing ? input.seconds * preset->speed : 0.0F;
    if (preset == nullptr) {
      if (input.border != nullptr) {
        wlr_scene_node_set_animation(input.border, FX_SLOT_BORDER_EFFECT, nullptr, nullptr);
      }
      untrack(input.border);
    } else {
      fx_animation_parameters parameters{};
      parameters.scale = input.scale;
      registry.fillTimeUniforms(parameters, seconds, *preset, shader);
      if (preset->light) {
        parameters.light = {
            .enabled = true,
            .spread = static_cast<float>(preset->light->spread) * input.scale,
            .intensity = preset->light->intensity,
            .threshold = preset->light->threshold,
        };
      }
      wlr_scene_node_set_animation(input.border, FX_SLOT_BORDER_EFFECT, shader, &parameters);
      track(input.border);
      registry.updateInstance(
          input.border,
          {
              .output = input.output,
              .visible = wlr_scene_node_visible_in_box(input.border, &input.outputBox),
              .readsTime = fx_effect_shader_reads(shader, "umbriel_time"),
              .advancing = advancing && input.clockAdvancing,
          }
      );
    }
    applyFrame(input);
    if (!m_backdrop.empty()) {
      fx_effect_shader* backdrop = registry.preset(m_backdrop, EffectKind::Backdrop);
      for (wlr_scene_node* node : input.backdrops) {
        if (node == nullptr) {
          continue;
        }
        if (backdrop != nullptr && node->enabled) {
          fx_animation_parameters parameters{};
          parameters.scale = input.scale;
          registry.fillTimeUniforms(parameters, input.seconds, *registry.presetConfig(m_backdrop), backdrop);
          wlr_scene_node_set_animation(node, FX_SLOT_WINDOW, backdrop, &parameters);
          track(node);
          registry.updateInstance(
              node,
              {
                  .output = input.output,
                  .visible = wlr_scene_node_visible_in_box(node, &input.outputBox),
                  .readsTime = fx_effect_shader_reads(backdrop, "umbriel_time"),
                  .advancing = input.clockAdvancing,
              }
          );
        } else {
          wlr_scene_node_set_animation(node, FX_SLOT_WINDOW, nullptr, nullptr);
          untrack(node);
        }
      }
    }
    applyWindowSlots(input, preset, seconds, advancing);
  }

  void ViewEffects::applyFrame(const ApplyInput& input) {
    if (input.frame == nullptr) {
      return;
    }
    EffectRegistry& registry = effectRegistry();
    const void* owner = input.border != nullptr ? &input.border->addons : nullptr;
    const bool enabled = input.gate.decorated && !input.gate.fullscreen && !m_frame.empty();
    auto* shader = enabled ? registry.preset(m_frame, EffectKind::Frame) : nullptr;
    const auto* preset = shader != nullptr ? registry.presetConfig(m_frame) : nullptr;
    wlr_scene_border* border = nullptr;
    if (input.border != nullptr && input.border->type == WLR_SCENE_NODE_BORDER) {
      border = wlr_scene_border_from_node(input.border);
    } else if (input.border != nullptr && input.border->type == WLR_SCENE_NODE_TREE) {
      wlr_scene_node* child;
      wl_list_for_each(child, &wlr_scene_tree_from_node(input.border)->children, link) {
        if (child->enabled && child->type == WLR_SCENE_NODE_BORDER) {
          border = wlr_scene_border_from_node(child);
          break;
        }
      }
    }
    wlr_box bounds{};
    if (preset == nullptr || border == nullptr || !wlr_scene_node_effect_bounds(input.frame, &bounds)) {
      wlr_scene_node_set_animation(input.frame, FX_SLOT_FRAME, nullptr, nullptr);
      untrack(owner);
      return;
    }
    int tx = 0, ty = 0, bx = 0, by = 0;
    wlr_scene_node_coords(input.frame, &tx, &ty);
    wlr_scene_node_coords(&border->node, &bx, &by);
    const int expand = wlr_scene_node_animation_expand(input.frame);
    const auto width = static_cast<float>(bounds.width + 2 * expand);
    const auto height = static_cast<float>(bounds.height + 2 * expand);
    wlr_box hole = border->clipped_region.area;
    hole.x += bx - tx - bounds.x + expand;
    hole.y += by - ty - bounds.y + expand;
    const int thickness = border->inner_width + border->outer_width;
    fx_animation_parameters parameters{};
    parameters.scale = input.scale;
    const auto vec4 = [&](const char* name, std::array<float, 4> values) {
      auto* uniform = fx_parameters_add_uniform(&parameters, name, FX_UNIFORM_VEC4, 1);
      std::ranges::copy(values, uniform->floats);
    };
    vec4("umbriel_curve_box", {expand / width, expand / height, bounds.width / width, bounds.height / height});
    vec4("umbriel_frame_inner", {hole.x / width, hole.y / height, hole.width / width, hole.height / height});
    vec4(
        "umbriel_frame_outer",
        {(hole.x - thickness) / width, (hole.y - thickness) / height, (hole.width + 2 * thickness) / width,
         (hole.height + 2 * thickness) / height}
    );
    vec4(
        "umbriel_frame_data",
        {border->outer_corners.top_left / input.scale, border->clipped_region.corners.top_left / input.scale,
         input.opacity, input.gate.focused ? 1.0F : 0.0F}
    );
    auto* curve = fx_parameters_add_uniform(&parameters, "umbriel_curvature", FX_UNIFORM_VEC2, 1);
    std::ranges::copy(input.curvature, curve->floats);
    const bool advancing = preset->animated && preset->speed > 0.0F;
    registry.fillTimeUniforms(parameters, advancing ? input.seconds * preset->speed : 0.0F, *preset, shader);
    wlr_scene_node_set_animation(input.frame, FX_SLOT_FRAME, shader, &parameters);
    track(owner);
    registry.updateInstance(
        owner,
        {
            .output = input.output,
            .visible = wlr_scene_node_visible_in_box(input.frame, &input.outputBox),
            .readsTime = fx_effect_shader_reads(shader, "umbriel_time"),
            .advancing = advancing && input.clockAdvancing,
        }
    );
  }

  void ViewEffects::applyWindowSlots(
      const ApplyInput& input, const EffectPreset* border, float borderSeconds, bool borderAdvancing
  ) {
    if (input.surface == nullptr) {
      return;
    }
    EffectRegistry& registry = effectRegistry();
    // Window slot: the default or window_effect preset, regardless of focus. Overlay: the border preset's window
    // preset, only while the border effect applies.
    const EffectPreset* windowPreset = m_window.empty() ? nullptr : registry.presetConfig(m_window);
    fx_effect_shader* windowShader = windowPreset != nullptr ? registry.preset(m_window, EffectKind::Window) : nullptr;
    const EffectPreset* overlayPreset =
        border != nullptr && !border->overlay.empty() ? registry.presetConfig(border->overlay) : nullptr;
    fx_effect_shader* overlayShader =
        overlayPreset != nullptr ? registry.preset(border->overlay, EffectKind::Window) : nullptr;
    const auto bindSlot = [&](wlr_scene_node* node, unsigned slot, const EffectPreset* preset, fx_effect_shader* shader,
                              float seconds) {
      if (shader == nullptr) {
        wlr_scene_node_set_animation(node, slot, nullptr, nullptr);
        return;
      }
      fx_animation_parameters parameters{};
      parameters.scale = input.scale;
      registry.fillTimeUniforms(parameters, seconds, *preset, shader);
      wlr_scene_node_set_animation(node, slot, shader, &parameters);
    };
    const auto bind = [&](wlr_scene_node* node) {
      bindSlot(node, FX_SLOT_WINDOW, windowPreset, windowShader, input.seconds);
      bindSlot(node, FX_SLOT_OVERLAY, overlayPreset, overlayShader, borderSeconds);
    };
    // The enabled glass/blur node owns the complete material rectangle. Its
    // continuations run before the single final mask, including an attached SSD.
    const bool shared = !input.backdrops.empty() && input.backdrops[0] != nullptr && input.backdrops[0]->enabled;
    if (shared) {
      clearWindowEffectSlots(input.surface);
    } else {
      bind(input.surface);
    }
    for (size_t i = 0; i < std::min(input.backdrops.size(), size_t{2}); ++i) {
      auto* node = input.backdrops[i];
      if (node == nullptr) {
        continue;
      }
      const bool enabled = shared && node->enabled;
      bindSlot(node, FX_SLOT_MATERIAL_WINDOW, windowPreset, enabled ? windowShader : nullptr, input.seconds);
      bindSlot(node, FX_SLOT_MATERIAL_OVERLAY, overlayPreset, enabled ? overlayShader : nullptr, borderSeconds);
    }
    // The isolated toplevel capture shows window effects only when effects are included in captures.
    if (config().effects.inCapture) {
      if (input.captureSurface != nullptr) {
        bind(input.captureSurface);
      }
    } else {
      clearWindowEffectSlots(input.captureSurface);
    }
    // Two instances on the surface node, keyed by the node and by its addons member so each has its own owner: the
    // window slot follows the output's clock, the overlay advances only while the border's clock does.
    const bool visible = (windowShader != nullptr || overlayShader != nullptr)
        && wlr_scene_node_visible_in_box(input.surface, &input.outputBox);
    const auto instance = [&](const void* owner, const fx_effect_shader* program, bool advancing) {
      if (program == nullptr) {
        untrack(owner);
        return;
      }
      track(owner);
      registry.updateInstance(
          owner,
          {
              .output = input.output,
              .visible = visible,
              .readsTime = fx_effect_shader_reads(program, "umbriel_time"),
              .advancing = advancing && input.clockAdvancing,
          }
      );
    };
    instance(input.surface, windowShader, true);
    instance(&input.surface->addons, overlayShader, borderAdvancing);
  }

  void ViewEffects::detach() {
    EffectRegistry& registry = effectRegistry();
    for (const void* owner : m_owners) {
      registry.removeInstance(owner);
    }
    m_owners.clear();
  }

  void ViewEffects::detachNodes(
      wlr_scene_node* surface, wlr_scene_node* border, wlr_scene_node* backdrop, wlr_scene_node* titlebar
  ) {
    untrack(titlebar);
    untrack(backdrop);
    untrack(surface);
    if (surface != nullptr) {
      untrack(&surface->addons);
    }
    if (border != nullptr) {
      untrack(&border->addons);
    }
    untrack(border);
  }

} // namespace umbriel
