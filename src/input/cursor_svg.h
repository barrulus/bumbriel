#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct wlr_buffer;

namespace umbriel {

  class SvgCursorWorker;

  struct SvgCursorSource {
    std::shared_ptr<const std::string> data;
    double width = 0;
    double height = 0;
    double nominalSize = 0;
    double hotspotX = 0;
    double hotspotY = 0;
  };

  // A directory of <name>.svg cursor files plus an optional theme.toml with
  // per-cursor and theme-default hotspots (normalized 0..1). Renders on demand
  // through librsvg and caches buffers; see docs/user/pointer-and-focus.md.
  class SvgCursorTheme {
  public:
    explicit SvgCursorTheme(std::string_view directory);
    ~SvgCursorTheme();

    SvgCursorTheme(const SvgCursorTheme&) = delete;
    SvgCursorTheme& operator=(const SvgCursorTheme&) = delete;

    bool valid() const { return m_loaded; }
    bool failed() const;

    struct Image {
      wlr_buffer* buffer = nullptr;
      // Hotspot in logical cursor units, the space wlr_cursor_set_buffer
      // expects before it applies each output's scale.
      int32_t hotspotX = 0;
      int32_t hotspotY = 0;
      // Buffer scale: texture pixels per logical pixel, passed to
      // wlr_cursor_set_buffer so one buffer serves every output scale.
      float scale = 1.0F;
      int pixelWidth = 0;
      int pixelHeight = 0;
      // Animation: frameCount is 1 for static cursors; frameDelayMs is how long
      // this frame stays visible before the next (0 when static).
      int frame = 0;
      int frameCount = 1;
      int frameDelayMs = 0;
    };

    // Returns a cached rendered image, or nullptr when the theme lacks the
    // cursor, its hotspot metadata, or its SVG fails to parse.
    const Image* image(std::string_view name, int logicalSize);

    // Same as image() but for a specific animation frame; out-of-range frames
    // clamp to the first. Static cursors ignore `frame`.
    const Image* imageFrame(std::string_view name, int logicalSize, int frame);

    // Renders at the requested logical size for consumers that take a raw
    // buffer with no scale parameter (Xwayland's default cursor).
    std::optional<Image> xwaylandImage(std::string_view name, int size);

  private:
    struct Definition {
      SvgCursorSource svg;
      // Empty for static cursors; otherwise one parsed SVG per frame.
      std::vector<SvgCursorSource> frames;
      // Per-frame delay in milliseconds; empty means the default.
      std::vector<int> frameDelaysMs;
      double hotspotX = 0;
      double hotspotY = 0;
      bool hasHotspot = false;
    };

    struct RenderKey {
      int frame = 0;
      int width = 0;
      int height = 0;
      bool operator==(const RenderKey&) const = default;
    };

    struct RenderKeyHash {
      size_t operator()(const RenderKey& key) const {
        return (static_cast<size_t>(key.frame) * 2654435761U)
            ^ (static_cast<size_t>(key.width) * 73856093U)
            ^ static_cast<size_t>(key.height);
      }
    };

    static const SvgCursorSource* frameSvg(const Definition& definition, int frame);
    void loadThemeToml(const std::filesystem::path& path);
    void loadScalableTheme(const std::filesystem::path& dir);
    const Definition* definitionFor(std::string_view name, double& hotspotX, double& hotspotY) const;
    Image*
    cachedRender(const SvgCursorSource& svg, const std::string& name, int frame, int pixelWidth, int pixelHeight);

    std::unique_ptr<SvgCursorWorker> m_worker;
    bool m_loaded = false;
    std::unordered_map<std::string, Definition> m_definitions;
    std::unordered_map<std::string, std::unordered_map<RenderKey, Image, RenderKeyHash>> m_cache;
    double m_defaultHotspotX = 0;
    double m_defaultHotspotY = 0;
    bool m_hasDefaultHotspot = false;
  };

} // namespace umbriel
