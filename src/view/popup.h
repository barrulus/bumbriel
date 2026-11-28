#pragma once
#include "scene/surface_blur.h"

#include <list>
#include <wayland-server-core.h>

struct wlr_xdg_popup;
struct wlr_xdg_popup_configure;
struct wlr_scene_tree;

namespace umbriel {

  class View;
  class Popup {
  public:
    explicit Popup(wlr_xdg_popup* popup, wlr_scene_tree* parentTree = nullptr, wlr_scene_tree* captureTree = nullptr);
    ~Popup();
    void syncCurvature();
    void detachView() { m_view = nullptr; }

    Popup(const Popup&) = delete;
    Popup& operator=(const Popup&) = delete;

  private:
    static void onCommit(wl_listener* listener, void* data);
    static void onReposition(wl_listener* listener, void* data);
    static void onConfigure(wl_listener* listener, void* data);
    static void onMap(wl_listener* listener, void* data);
    static void onUnmap(wl_listener* listener, void* data);
    static void onDestroy(wl_listener* listener, void* data);

    void handleCommit();
    void handleReposition();
    void handleConfigure();
    void unconstrain();
    void handleMap();
    void handleDestroy();

    wlr_xdg_popup* m_popup = nullptr;
    View* m_view = nullptr;
    wlr_scene_tree* m_flatTree = nullptr;
    wl_listener m_flatDestroy{};
    wl_listener m_ackConfigure{};
    double m_anchorX = 0, m_anchorY = 0;
    double m_pendingAnchorX = 0, m_pendingAnchorY = 0;
    SurfaceBlur m_blur;
    std::list<wlr_xdg_popup_configure> m_repositions;

    wl_listener m_commit{};
    wl_listener m_reposition{};
    wl_listener m_configure{};
    wl_listener m_map{};
    wl_listener m_unmap{};
    wl_listener m_destroy{};
  };

} // namespace umbriel
