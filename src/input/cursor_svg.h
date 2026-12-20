#pragma once

#include <chrono>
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

  // Synchronous engine for the helper and standalone tests. Compositor
  // consumers use SvgCursorAsync, including for initial theme loading.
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
      // Retains the producer reference across cache eviction and theme reload.
      std::shared_ptr<wlr_buffer> buffer;
      // Stable only while this raster remains in this provider's cache.
      uint64_t cacheId = 0;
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

    // Returns an owned image value, or nullopt when the theme lacks the
    // cursor, its hotspot metadata, or its SVG fails to parse.
    std::optional<Image> image(std::string_view name, int logicalSize);

    // Same as image() but for a specific animation frame; out-of-range frames
    // clamp to the nearest valid frame. Static cursors ignore `frame`.
    std::optional<Image> imageFrame(std::string_view name, int logicalSize, int frame);

    // Renders at the requested logical size for consumers that take a raw
    // buffer with no scale parameter (Xwayland's default cursor).
    std::optional<Image> xwaylandImage(std::string_view name, int size);

  private:
    friend int runSvgCursorThemeWorker();
    SvgCursorTheme(std::string_view directory, bool localWorker);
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
      const std::string* source = nullptr;
      int width = 0;
      int height = 0;
      bool operator==(const RenderKey&) const = default;
    };

    struct RenderKeyHash {
      size_t operator()(const RenderKey& key) const {
        return std::hash<const std::string*>{}(key.source)
            ^ (static_cast<size_t>(key.width) * 73856093U)
            ^ static_cast<size_t>(key.height);
      }
    };

    struct CachedImage {
      Image image;
      size_t bytes = 0;
      uint64_t lastUse = 0;
    };

    static const SvgCursorSource* frameSvg(const Definition& definition, int frame);
    void loadThemeToml(const std::filesystem::path& path);
    void loadScalableTheme(const std::filesystem::path& dir);
    const Definition* definitionFor(std::string_view name, double& hotspotX, double& hotspotY) const;
    std::optional<Image> cachedRender(const SvgCursorSource& svg, int pixelWidth, int pixelHeight);
    std::optional<SvgCursorSource> loadSource(const std::filesystem::path& path, bool scalable = false);
    std::optional<std::string> loadMetadata(const std::filesystem::path& path);
    void addDefinition(const std::string& name, Definition definition);
    void accountFrames(size_t count);
    void checkLoadTime() const;

    std::unique_ptr<SvgCursorWorker> m_worker;
    bool m_loaded = false;
    bool m_limitExceeded = false;
    std::unordered_map<std::string, Definition> m_definitions;
    std::unordered_map<RenderKey, CachedImage, RenderKeyHash> m_cache;
    std::unordered_map<std::string, SvgCursorSource> m_sources;
    size_t m_sourceBytes = 0;
    size_t m_sourceFiles = 0;
    size_t m_metadataBytes = 0;
    size_t m_directoryEntries = 0;
    size_t m_frameReferences = 0;
    size_t m_cacheBytes = 0;
    uint64_t m_cacheClock = 0;
    std::chrono::steady_clock::time_point m_loadDeadline;
    double m_defaultHotspotX = 0;
    double m_defaultHotspotY = 0;
    bool m_hasDefaultHotspot = false;
  };

} // namespace umbriel
