#include "input/hit_rules.h"

#include "input/input_targets.h"
#include "input/surface_coordinates.h"
#include "layer/layer_surface.h"
#include "scene/desktop_outputs.h"
#include "scene/presentation_coords.h"
#include "scene/surface_hit.h"
#include "wlr.h"
#include "workspace/workspace.h"
#include "workspace/workspace_group.h"
#include "workspace/workspace_inventory.h"

namespace umbriel {

  bool overviewPassthroughLayer(const LayerSurface* layer) {
    if (layer == nullptr) {
      return false;
    }
    const uint32_t which = layer->layerSurface()->current.layer;
    return which == ZWLR_LAYER_SHELL_V1_LAYER_TOP || which == ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY;
  }

  bool isXdgPopupSurface(wlr_surface* surface) {
    return surface != nullptr && wlr_xdg_popup_try_from_wlr_surface(wlr_surface_get_root_surface(surface)) != nullptr;
  }

  // A bar is compositor-drawn, so the scene hit test never reports it: what the hit test did find wins when it sits
  // above the bar. Windows, their popups, X11 menus, and top or overlay panels do; background and bottom layer
  // surfaces, a wallpaper, lie below it.
  std::optional<TabHit> tabBarHitAt(const InputTargets& targets, double lx, double ly, const SurfaceHit& hit) {
    const bool covered =
        hit.view != nullptr || (hit.layer != nullptr ? overviewPassthroughLayer(hit.layer) : hit.surface != nullptr);
    if (covered) {
      return std::nullopt;
    }
    const WorkspaceGroup* group = targets.desktop.workspaces.groupOn(targets.outputs.at(lx, ly));
    Workspace* workspace = group != nullptr ? group->active() : nullptr;
    return workspace != nullptr ? workspace->tabs().tabAt(lx, ly) : std::nullopt;
  }

  std::optional<SurfacePoint>
  surfacePointAt(wlr_scene* scene, wlr_surface* surface, double scale, double lx, double ly) {
    if (surface == nullptr) {
      return std::nullopt;
    }

    SurfacePoint point{};
    if (surfaceLocalCoordinates(scene, surface, scale, lx, ly, &point.sx, &point.sy)) {
      return point;
    }
    return std::nullopt;
  }

} // namespace umbriel
