#include "view/popup.h"

#include "layer/layer_surface.h"
#include "layer/material/shell_material.h"
#include "scene/background_effect.h"
#include "scene/desktop_output.h"
#include "scene/effect_registry.h"
#include "scene/node.h"
#include "view/view.h"
#include "wlr.h"

#include <cassert>
#include <cmath>

namespace umbriel {

  Popup::Popup(
      wlr_xdg_popup* popup, wlr_scene_tree* parentTree, wlr_scene_tree* captureTree, const PopupServices& services
  )
      : m_popup(popup), m_services(services), m_blur(&services.effects) {
    if (parentTree == nullptr) {
      wlr_xdg_surface* parent = wlr_xdg_surface_try_from_wlr_surface(m_popup->parent);
      assert(parent != nullptr);
      parentTree = static_cast<wlr_scene_tree*>(parent->data);
    }
    View* owner = View::fromSurface(m_popup->parent);
    if (owner != nullptr && m_popup->parent == owner->role().surface()) {
      m_flatTree = wlr_scene_tree_create(owner->sceneTree());
    }
    if (m_flatTree != nullptr) {
      m_view = owner;
      m_flatTree->node.data = sceneNodeData(owner);
      parentTree = m_flatTree;
      m_flatDestroy.notify = [](wl_listener* listener, void*) {
        Popup* self = wl_container_of(listener, self, m_flatDestroy); // NOLINT(modernize-use-auto)
        wl_list_remove(&self->m_flatDestroy.link);
        self->m_flatTree = nullptr;
      };
      wl_signal_add(&m_flatTree->node.events.destroy, &m_flatDestroy);
      owner->registerFlatPopup(this);
    }
    m_popup->base->data = wlr_scene_xdg_surface_create(parentTree, m_popup->base);
    if (captureTree != nullptr) {
      wlr_scene_xdg_surface_create(captureTree, m_popup->base);
    }

    m_ackConfigure.notify = [](wl_listener* listener, void* data) {
      Popup* self = wl_container_of(listener, self, m_ackConfigure); // NOLINT(modernize-use-auto)
      const auto* configure = static_cast<wlr_xdg_surface_configure*>(data);
      auto rules = configure->popup_configure->rules;
      rules.size = {0, 0};
      rules.offset = {0, 0};
      wlr_box anchor{};
      wlr_xdg_positioner_rules_get_geometry(&rules, &anchor);
      self->m_pendingAnchorX = anchor.x;
      self->m_pendingAnchorY = anchor.y;
    };
    wl_signal_add(&m_popup->base->events.ack_configure, &m_ackConfigure);
    m_commit.notify = onCommit;
    wl_signal_add(&m_popup->base->surface->events.commit, &m_commit);
    m_reposition.notify = onReposition;
    wl_signal_add(&m_popup->events.reposition, &m_reposition);
    m_configure.notify = onConfigure;
    wl_signal_add(&m_popup->base->events.configure, &m_configure);
    m_map.notify = onMap;
    wl_signal_add(&m_popup->base->surface->events.map, &m_map);
    m_unmap.notify = onUnmap;
    wl_signal_add(&m_popup->base->surface->events.unmap, &m_unmap);
    m_destroy.notify = onDestroy;
    wl_signal_add(&m_popup->events.destroy, &m_destroy);
    livePopups().push_back(this);
  }

  void Popup::forgetBlur() { m_blur = SurfaceBlur(&m_services.effects); }

  Popup::~Popup() {
    if (m_view != nullptr) {
      m_view->unregisterFlatPopup(this);
    }
    if (m_flatTree != nullptr) {
      wlr_scene_node_destroy(&m_flatTree->node);
    }
    std::erase(livePopups(), this);
    if (m_commit.link.next != nullptr) {
      wl_list_remove(&m_ackConfigure.link);
      wl_list_remove(&m_commit.link);
      wl_list_remove(&m_reposition.link);
      wl_list_remove(&m_configure.link);
      wl_list_remove(&m_map.link);
      wl_list_remove(&m_unmap.link);
      wl_list_remove(&m_destroy.link);
    }
  }

  void Popup::onCommit(wl_listener* listener, void* /*data*/) {
    Popup* self = wl_container_of(listener, self, m_commit); // NOLINT(modernize-use-auto)
    self->handleCommit();
  }

  void Popup::onReposition(wl_listener* listener, void* /*data*/) {
    Popup* self = wl_container_of(listener, self, m_reposition); // NOLINT(modernize-use-auto)
    self->handleReposition();
  }

  void Popup::onConfigure(wl_listener* listener, void* /*data*/) {
    Popup* self = wl_container_of(listener, self, m_configure); // NOLINT(modernize-use-auto)
    self->handleConfigure();
  }

  void Popup::onMap(wl_listener* listener, void* /*data*/) {
    Popup* self = wl_container_of(listener, self, m_map); // NOLINT(modernize-use-auto)
    self->handleMap();
  }

  void Popup::onUnmap(wl_listener* listener, void* /*data*/) {
    Popup* self = wl_container_of(listener, self, m_unmap); // NOLINT(modernize-use-auto)
    if (View* view = View::fromSurface(self->m_popup->parent); view != nullptr && self->m_blur.node() != nullptr) {
      view->effectBindings().effects().detachNodes(nullptr, nullptr, &self->m_blur.node()->node);
    }
    self->m_blur.hide();
    self->m_services.shellMaterial.updatePopup(self->m_popup->base->surface, nullptr, {});
    self->m_repositions.clear();
  }

  void Popup::onDestroy(wl_listener* listener, void* /*data*/) {
    Popup* self = wl_container_of(listener, self, m_destroy); // NOLINT(modernize-use-auto)
    self->handleDestroy();
  }

  void Popup::syncCurvature() {
    if (m_view == nullptr || m_flatTree == nullptr) {
      return;
    }
    auto* root = static_cast<wlr_scene_tree*>(m_view->role().toplevel()->base->data);
    // The positioner's anchor rectangle is in the parent's window geometry.
    // Translating the whole popup preserves gravity, offsets and submenu layout.
    double x = m_anchorX;
    double y = m_anchorY;
    const double sourceX = x, sourceY = y;
    fx_curvature_to_display(&m_view->curvature(), &x, &y);
    // Keep popup pixels above the casing, including when the glass is flat.
    const bool framed = m_view->chrome().decorated()
        && !m_view->role().scheduledFullscreen()
        && m_services.effects.preset(m_view->effectBindings().effects().frameName(), EffectKind::Frame) != nullptr;
    const bool curved = m_view->curvatureActive() || framed;
    wlr_scene_tree* parent = curved ? m_view->sceneTree() : root;
    if (m_flatTree->node.parent != parent) {
      wlr_scene_node_reparent(&m_flatTree->node, parent);
    }
    wlr_scene_node_set_position(
        &m_flatTree->node, curved ? root->node.x + static_cast<int>(std::lround(x - sourceX)) : 0,
        curved ? root->node.y + static_cast<int>(std::lround(y - sourceY)) : 0
    );
    wlr_scene_node_set_enabled(&m_flatTree->node, root->node.enabled);
  }

  std::vector<Popup*>& Popup::livePopups() {
    static std::vector<Popup*> popups;
    return popups;
  }

  Popup* Popup::fromSurface(wlr_surface* surface) {
    wl_listener* listener = wl_signal_get(&surface->events.commit, onCommit);
    if (listener == nullptr) {
      return nullptr;
    }
    Popup* popup = wl_container_of(listener, popup, m_commit); // NOLINT(modernize-use-auto)
    return popup;
  }

  void Popup::refreshAllBlur() {
    for (Popup* popup : livePopups()) {
      popup->updateBlur();
    }
  }

  void Popup::updateBlur() {
    auto* tree = static_cast<wlr_scene_tree*>(m_popup->base->data);
    m_services.shellMaterial.updatePopup(m_popup->base->surface, tree, m_popup->base->geometry);
    if (tree == nullptr) {
      return;
    }
    // An unmapped popup draws nothing, so it must not blur anything either. Its window geometry outlives the unmap
    // and the host tree is not disabled, so the box checks below cannot stand in for the map state: without this,
    // the commit that drops the buffer turns the node back on, and every blur refresh keeps it on.
    if (!m_popup->base->surface->mapped) {
      m_blur.hide();
      return;
    }
    const wlr_box& geometry = m_popup->base->geometry;
    SurfaceBlurOptions blurOptions;
    if (LayerSurface* layer = LayerSurface::fromSurface(m_popup->parent)) {
      blurOptions = layer->popupBlurOptions();
    } else if (View* view = View::fromSurface(m_popup->parent)) {
      blurOptions = view->chrome().decoration().popupBlurOptions();
    }
    // A client-requested region follows the popup's own surface, like the rule. The popup surface is drawn 1:1 from
    // its geometry origin, so that box is what the blur node shows.
    const pixman_region32_t* clientRegion = m_services.backgroundEffects.region(m_popup->base->surface);
    m_blur.update(
        tree, m_popup->base->surface,
        {.node = {0, 0, geometry.width, geometry.height},
         .surface = geometry,
         .corners = corner_radii_none(),
         .client = {.region = clientRegion, .source = geometry}},
        blurOptions
    );
  }

  void Popup::syncBackdrop() {
    if (View* view = View::fromSurface(m_popup->parent);
        view != nullptr && !view->effectBindings().effects().backdropName().empty()) {
      view->effectBindings().sync();
    }
  }

  void Popup::handleCommit() {
    m_anchorX = m_pendingAnchorX;
    m_anchorY = m_pendingAnchorY;
    syncCurvature();
    updateBlur();
    syncBackdrop();
    if (!m_popup->base->initial_commit) {
      return;
    }

    // New popups miss the parent's map/workspace-time scale notify; tell them the parent's output scale before the
    // first configure so scale-aware clients size and map input correctly from frame one.
    DesktopOutput* output = nullptr;
    if (LayerSurface* layer = LayerSurface::fromSurface(m_popup->parent)) {
      output = layer->output();
    } else if (View* view = View::fromSurface(m_popup->parent)) {
      output = view->currentOutput();
    }
    if (output != nullptr) {
      wlr_xdg_surface_for_each_surface(m_popup->base, &DesktopOutput::notifySurfaceScaleIter, output);
    }

    unconstrain();
  }

  void Popup::handleReposition() {
    constexpr size_t kMaxPendingRepositions = 64;
    unconstrain();
    // Clients can wait for a particular token before drawing. Preserve each request's placement and token until
    // wlroots sends its configure, then schedule the next request through the same configure path. Coalesce at the
    // tail if a client floods repositions faster than configures drain.
    if (m_repositions.size() >= kMaxPendingRepositions) {
      m_repositions.back() = m_popup->scheduled;
    } else {
      m_repositions.push_back(m_popup->scheduled);
    }
    m_popup->scheduled = m_repositions.front();
  }

  void Popup::handleConfigure() {
    if (m_repositions.empty()) {
      return;
    }
    m_repositions.pop_front();
    if (!m_repositions.empty()) {
      m_popup->scheduled = m_repositions.front();
      unconstrain();
    }
  }

  void Popup::unconstrain() {
    if (LayerSurface* layer = LayerSurface::fromSurface(m_popup->parent)) {
      layer->unconstrainPopup(m_popup);
    } else if (View* view = View::fromSurface(m_popup->parent)) {
      view->placement().unconstrainPopup(m_popup);
    }
    // Unconstraining schedules the configure, but it is skipped while the parent is not shown or has no output. A
    // client must not draw before its first configure, and some block until it arrives. A configure already
    // scheduled is reused, not sent twice.
    wlr_xdg_surface_schedule_configure(m_popup->base);
  }

  void Popup::handleMap() {
    // The map signal and the commit that maps the surface are not ordered relative to each other, so the blur is
    // derived here as well as on commit.
    updateBlur();
    syncBackdrop();
    // Only a grabbing popup owns the keyboard. A toplevel's popup reaches it through its already focused window.
    if (m_popup->seat == nullptr) {
      return;
    }
    if (LayerSurface* layer = LayerSurface::fromSurface(m_popup->parent)) {
      layer->focusForPopupGrab();
    }
  }

  void Popup::handleDestroy() {
    wl_list_remove(&m_ackConfigure.link);
    if (View* view = View::fromSurface(m_popup->parent); view != nullptr && m_blur.node() != nullptr) {
      view->effectBindings().effects().detachNodes(nullptr, nullptr, &m_blur.node()->node);
    }
    wl_list_remove(&m_commit.link);
    wl_list_remove(&m_reposition.link);
    wl_list_remove(&m_configure.link);
    wl_list_remove(&m_map.link);
    wl_list_remove(&m_unmap.link);
    wl_list_remove(&m_destroy.link);
    m_commit.link.next = nullptr;
    m_reposition.link.next = nullptr;
    m_configure.link.next = nullptr;
    m_map.link.next = nullptr;
    m_unmap.link.next = nullptr;
    m_destroy.link.next = nullptr;
    delete this;
  }

} // namespace umbriel
