#pragma once
#include "wlr.h"

namespace umbriel {
  inline wlr_scene_node* surfaceSceneNode(wlr_scene* scene, wlr_surface* target) {
    struct Search {
      wlr_surface* surface;
      wlr_scene_node* node;
    } search{target, nullptr};
    wlr_scene_node_for_each_buffer(
        &scene->tree.node,
        [](wlr_scene_buffer* buffer, int, int, void* data) {
          auto& found = *static_cast<Search*>(data);
          auto* surface = wlr_scene_surface_try_from_buffer(buffer);
          if (found.node == nullptr && surface != nullptr && surface->surface == found.surface) {
            found.node = &buffer->node;
          }
        },
        &search
    );
    return search.node;
  }

  // scale is surface-local units per scene unit (including legacy Xwayland scale).
  inline bool surfaceLocalCoordinates(
      wlr_scene* scene, wlr_surface* surface, double scale, double lx, double ly, double* sx, double* sy
  ) {
    auto* node = surfaceSceneNode(scene, surface);
    if (node == nullptr || !wlr_scene_node_to_local(node, lx, ly, sx, sy)) {
      return false;
    }
    wlr_box clip{};
    wlr_scene_surface_get_clip(wlr_scene_surface_try_from_buffer(wlr_scene_buffer_from_node(node)), &clip);
    *sx = (*sx + clip.x) * scale;
    *sy = (*sy + clip.y) * scale;
    return true;
  }

  inline bool surfaceLayoutCoordinates(
      wlr_scene* scene, wlr_surface* surface, double scale, double sx, double sy, double* lx, double* ly
  ) {
    auto* node = surfaceSceneNode(scene, surface);
    if (node == nullptr) {
      return false;
    }
    wlr_box clip{};
    wlr_scene_surface_get_clip(wlr_scene_surface_try_from_buffer(wlr_scene_buffer_from_node(node)), &clip);
    wlr_scene_node_from_local(node, sx / scale - clip.x, sy / scale - clip.y, lx, ly);
    return true;
  }
} // namespace umbriel
