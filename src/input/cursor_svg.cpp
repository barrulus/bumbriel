#include "input/cursor_svg.h"

#include "core/log.h"
#include "input/cursor_svg_limits.h"
#include "input/cursor_svg_worker.h"
#include "scene/cairo_buffer.h"

#include <algorithm>
#include <array>
#include <cairo.h>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>
#include <string>
#include <toml++/toml.hpp>
#include <utility>

extern "C" {
#include <wlr/types/wlr_buffer.h>
}

namespace umbriel {
  namespace {
    constexpr Logger kLog("cursor-svg");

    // Rendered at 4x the logical size, capped, so one buffer stays crisp on
    // fractional and 2x-4x outputs; wlroots scales it down per output.
    constexpr double kSupersample = 4.0;
    constexpr int kMaxPixels = 256;
    // Delay applied to frames without an explicit `delays` entry in theme.toml.
    constexpr int kDefaultFrameDelayMs = 100;

    class ThemeLimit final : public std::runtime_error {
    public:
      using std::runtime_error::runtime_error;
    };

    void consume(size_t& used, size_t amount, size_t limit, const char* label) {
      if (amount > limit - used) {
        throw ThemeLimit(label);
      }
      used += amount;
    }

    std::optional<std::string> readFile(const std::filesystem::path& file, size_t limit) {
      std::error_code ec;
      if (!std::filesystem::is_regular_file(file, ec)) {
        return std::nullopt;
      }
      std::ifstream in(file, std::ios::binary);
      if (!in) {
        return std::nullopt;
      }
      std::string data;
      std::array<char, 16384> chunk;
      while (in && data.size() <= limit) {
        const size_t count = std::min(chunk.size(), limit + 1 - data.size());
        in.read(chunk.data(), static_cast<std::streamsize>(count));
        data.append(chunk.data(), static_cast<size_t>(in.gcount()));
      }
      if (data.size() > limit) {
        throw ThemeLimit("individual source/metadata file size");
      }
      if (in.bad()) {
        return std::nullopt;
      }
      return data;
    }

    std::optional<std::pair<double, double>> logicalDimensions(const SvgCursorSource& svg, int size) {
      const double width =
          svg.nominalSize > 0 ? std::floor(svg.width * (size / svg.nominalSize)) : (svg.width / svg.height) * size;
      const double height = svg.nominalSize > 0 ? std::floor(svg.height * (size / svg.nominalSize)) : size;
      if (!std::isfinite(width)
          || !std::isfinite(height)
          || width > std::numeric_limits<int32_t>::max()
          || height > std::numeric_limits<int32_t>::max()) {
        kLog.warn("SVG cursor dimensions are too large");
        return std::nullopt;
      }
      return std::pair{std::max(1.0, width), std::max(1.0, height)};
    }

    bool parseHotspotPair(const toml::table& table, double& x, double& y) {
      const toml::node* xn = table.get("hotspot_x");
      const toml::node* yn = table.get("hotspot_y");
      const auto xv = xn != nullptr ? xn->value<double>() : std::nullopt;
      const auto yv = yn != nullptr ? yn->value<double>() : std::nullopt;
      if (!xv
          || !yv
          || !std::isfinite(*xv)
          || !std::isfinite(*yv)
          || *xv < 0.0
          || *xv > 1.0
          || *yv < 0.0
          || *yv > 1.0) {
        return false;
      }
      x = *xv;
      y = *yv;
      return true;
    }

    // Loads the `frames`/`delays` arrays of a [cursor.<name>] table. Frame
    // paths are relative to the theme directory and must stay inside it.
    template <typename Load>
    bool loadFrames(
        Load&& load, const toml::table& entry, const std::filesystem::path& themeDir,
        std::vector<SvgCursorSource>& frames, std::vector<int>& delays
    ) {
      const toml::node* framesNode = entry.get("frames");
      const auto* framesArray = framesNode != nullptr ? framesNode->as_array() : nullptr;
      if (framesArray == nullptr || framesArray->size() < 2) {
        return false;
      }
      frames.clear();
      delays.clear();
      frames.reserve(framesArray->size());
      for (const toml::node& node : *framesArray) {
        const auto framePath = node.value<std::string>();
        if (!framePath || framePath->empty() || framePath->front() == '/' || framePath->contains("..")) {
          kLog.warn("ignoring unsafe cursor frame path '{}'", framePath ? *framePath : std::string());
          return false;
        }
        const std::filesystem::path file = themeDir / *framePath;
        std::error_code ec;
        if (!std::filesystem::is_regular_file(file, ec)) {
          kLog.warn("ignoring missing cursor frame '{}'", file.string());
          return false;
        }
        auto parsed = load(file);
        if (!parsed) {
          kLog.warn("ignoring unparseable cursor frame '{}'", file.string());
          return false;
        }
        frames.push_back(std::move(*parsed));
      }
      if (const toml::node* delaysNode = entry.get("delays"); delaysNode != nullptr) {
        if (const auto* delaysArray = delaysNode->as_array()) {
          for (const toml::node& node : *delaysArray) {
            if (delays.size() == frames.size()) {
              break;
            }
            if (const auto delay = node.value<int>()) {
              delays.push_back(std::max(0, *delay));
            }
          }
        }
      }
      return true;
    }

    wlr_buffer* renderSvg(SvgCursorWorker& worker, const SvgCursorSource& svg, int pixelWidth, int pixelHeight) {
      auto result = worker.request(*svg.data, false, pixelWidth, pixelHeight);
      if (!result) {
        return nullptr;
      }
      cairo_surface_t* surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, pixelWidth, pixelHeight);
      if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(surface);
        return nullptr;
      }
      unsigned char* pixels = cairo_image_surface_get_data(surface);
      const int stride = cairo_image_surface_get_stride(surface);
      for (int y = 0; y < pixelHeight; ++y) {
        std::memcpy(pixels + y * stride, result->pixels.data() + y * pixelWidth * 4, pixelWidth * 4);
      }
      cairo_surface_mark_dirty(surface);
      return createCairoBuffer(surface);
    }

  } // namespace

  void SvgCursorTheme::checkLoadTime() const {
    if (std::chrono::steady_clock::now() >= m_loadDeadline) {
      throw ThemeLimit("theme load time");
    }
  }

  void SvgCursorTheme::accountFrames(size_t count) {
    checkLoadTime();
    if (count > SvgCursorLimits::framesPerCursor) {
      throw ThemeLimit("frames per cursor");
    }
    consume(m_frameReferences, count, SvgCursorLimits::frameReferences, "theme frame references");
  }

  void SvgCursorTheme::addDefinition(const std::string& name, Definition definition) {
    checkLoadTime();
    if (!m_definitions.contains(name) && m_definitions.size() >= SvgCursorLimits::cursorNames) {
      throw ThemeLimit("cursor names");
    }
    m_definitions[name] = std::move(definition);
  }

  std::optional<std::string> SvgCursorTheme::loadMetadata(const std::filesystem::path& path) {
    checkLoadTime();
    auto data = readFile(path, SvgCursorLimits::metadataBytes);
    if (data) {
      consume(m_metadataBytes, data->size(), SvgCursorLimits::themeMetadataBytes, "theme metadata bytes");
    }
    checkLoadTime();
    return data;
  }

  std::optional<SvgCursorSource> SvgCursorTheme::loadSource(const std::filesystem::path& path, bool scalable) {
    checkLoadTime();
    std::error_code ec;
    const auto canonical = std::filesystem::canonical(path, ec);
    if (ec) {
      return std::nullopt;
    }
    // The same physical SVG can be addressed by aliases and multiple frames.
    // Scalable and flat metadata use different intrinsic geometry conventions.
    const std::string key = canonical.string() + (scalable ? "/scalable" : "/flat");
    if (const auto found = m_sources.find(key); found != m_sources.end()) {
      return found->second;
    }
    consume(m_sourceFiles, 1, SvgCursorLimits::sourceFiles, "source file attempts");
    auto data = readFile(canonical, SvgCursorWorker::kMaxSourceBytes);
    if (!data) {
      return std::nullopt;
    }
    // Charge capacity, including failed parses, so retained storage and repeated
    // bad input cannot exceed the same aggregate budget.
    consume(m_sourceBytes, data->capacity(), SvgCursorLimits::themeSourceBytes, "theme source bytes");
    auto result = m_worker->request(*data, scalable, 0, 0, m_loadDeadline);
    checkLoadTime();
    if (!result) {
      return std::nullopt;
    }
    SvgCursorSource source;
    source.data = std::make_shared<const std::string>(std::move(*data));
    source.width = result->width;
    source.height = result->height;
    m_sources.emplace(key, source);
    return source;
  }

  SvgCursorTheme::SvgCursorTheme(std::string_view directory) : SvgCursorTheme(directory, false) {}

  SvgCursorTheme::SvgCursorTheme(std::string_view directory, bool localWorker)
      : m_worker(new SvgCursorWorker(localWorker)),
        m_loadDeadline(std::chrono::steady_clock::now() + SvgCursorLimits::loadTime) {
    const std::filesystem::path dir{directory};
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) {
      kLog.warn("cursor theme '{}' is not a directory", directory);
      return;
    }
    try {
      // KDE/GNOME cursors_scalable layout: <theme>/cursors_scalable/<name>/
      // with SVG frames plus a metadata.json. When present it is the theme's
      // cursor source; the flat <name>.svg scan below covers Umbriel-native
      // themes. theme.toml still applies on top for hotspot overrides.
      const std::filesystem::path scalableDir = dir / "cursors_scalable";
      if (std::filesystem::is_directory(scalableDir, ec)) {
        loadScalableTheme(scalableDir);
      } else {
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
          checkLoadTime();
          consume(m_directoryEntries, 1, SvgCursorLimits::directoryEntries, "directory entries");
          if (ec) {
            kLog.warn("cannot list cursor theme '{}': {}", directory, ec.message());
            return;
          }
          if (!entry.is_regular_file(ec) || entry.path().extension() != ".svg") {
            continue;
          }
          accountFrames(1);
          auto parsed = loadSource(entry.path());
          if (!parsed) {
            kLog.warn("ignoring unparseable cursor SVG '{}'", entry.path().string());
            continue;
          }
          Definition definition;
          definition.svg = std::move(*parsed);
          addDefinition(entry.path().stem().string(), std::move(definition));
        }
      }

      loadThemeToml(dir / "theme.toml");

      // Real-world themes frequently omit `default`; left_ptr is the arrow every
      // theme must have, so alias it rather than falling back to Xcursor.
      if (!m_definitions.contains("default") && m_definitions.contains("left_ptr")) {
        const auto& arrow = m_definitions["left_ptr"];
        accountFrames(arrow.frames.empty() ? 1 : arrow.frames.size());
        addDefinition("default", m_definitions["left_ptr"]);
      }

      if (m_definitions.empty()) {
        kLog.warn("cursor theme '{}' contains no usable SVG cursors", directory);
      }
      checkLoadTime();
      m_loaded = true;
    } catch (const ThemeLimit& error) {
      kLog.warn("rejecting SVG cursor theme '{}': exceeded {} budget", directory, error.what());
      m_definitions.clear();
      m_sources.clear();
      m_worker.reset();
      m_limitExceeded = true;
    }
  }

  SvgCursorTheme::~SvgCursorTheme() = default;

  bool SvgCursorTheme::failed() const { return m_limitExceeded || (m_worker != nullptr && m_worker->failed()); }

  void SvgCursorTheme::loadScalableTheme(const std::filesystem::path& dir) {
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
      checkLoadTime();
      consume(m_directoryEntries, 1, SvgCursorLimits::directoryEntries, "directory entries");
      if (ec) {
        kLog.warn("cannot list scalable cursor theme '{}': {}", dir.string(), ec.message());
        return;
      }
      // is_directory() follows symlinks, so aliased cursor dirs resolve here.
      if (!entry.is_directory(ec)) {
        continue;
      }
      const std::string name = entry.path().filename().string();
      const auto metaIn = loadMetadata(entry.path() / "metadata.json");
      if (!metaIn) {
        kLog.warn("scalable cursor '{}' has no metadata.json", name);
        continue;
      }
      const auto meta = nlohmann::json::parse(
          *metaIn,
          [](int depth, nlohmann::json::parse_event_t, nlohmann::json&) {
            if (depth > SvgCursorLimits::jsonDepth) {
              throw ThemeLimit("JSON nesting");
            }
            return true;
          },
          false
      );
      if (meta.is_discarded() || !meta.is_array() || meta.empty()) {
        kLog.warn("scalable cursor '{}' has invalid metadata.json", name);
        continue;
      }

      accountFrames(meta.size());
      std::vector<SvgCursorSource> frames;
      std::vector<int> delays;
      bool ok = true;
      for (const auto& element : meta) {
        if (!element.is_object()) {
          ok = false;
          break;
        }
        const auto filenameIt = element.find("filename");
        const std::string filename =
            filenameIt != element.end() && filenameIt->is_string() ? filenameIt->get<std::string>() : std::string{};
        const auto file = entry.path() / filename;
        if (filename.empty() || filename.front() == '/' || filename.contains("..")) {
          kLog.warn("scalable cursor '{}' frame '{}' is missing", name, filename);
          ok = false;
          break;
        }
        auto parsed = loadSource(file, true);
        if (!parsed) {
          kLog.warn("ignoring unparseable scalable cursor frame '{}'", file.string());
          ok = false;
          break;
        }
        const auto nominalIt = element.find("nominal_size");
        const auto hxIt = element.find("hotspot_x");
        const auto hyIt = element.find("hotspot_y");
        parsed->nominalSize = nominalIt != element.end() && nominalIt->is_number() ? nominalIt->get<double>() : 0;
        parsed->hotspotX = hxIt != element.end() && hxIt->is_number() ? hxIt->get<double>() : 0;
        parsed->hotspotY = hyIt != element.end() && hyIt->is_number() ? hyIt->get<double>() : 0;
        if (!std::isfinite(parsed->nominalSize) || parsed->nominalSize <= 0) {
          kLog.warn("scalable cursor '{}' has no valid nominal size; using its canvas width", name);
          parsed->nominalSize = parsed->width;
        }
        if (!std::isfinite(parsed->hotspotX) || !std::isfinite(parsed->hotspotY)) {
          kLog.warn("scalable cursor '{}' has invalid frame geometry", name);
          ok = false;
          break;
        }
        if (hxIt == element.end() || !hxIt->is_number() || hyIt == element.end() || !hyIt->is_number()) {
          kLog.warn("scalable cursor '{}' has missing frame hotspot coordinates", name);
        }
        const auto delay = element.find("delay");
        int frameDelay = kDefaultFrameDelayMs;
        if (delay != element.end()) {
          if (delay->is_number()) {
            const double value = delay->get<double>();
            if (std::isfinite(value) && value >= 0 && value <= std::numeric_limits<int>::max()) {
              frameDelay = static_cast<int>(value);
            } else {
              kLog.warn("scalable cursor '{}' has invalid frame delay; using {} ms", name, kDefaultFrameDelayMs);
            }
          } else {
            kLog.warn("scalable cursor '{}' has invalid frame delay; using {} ms", name, kDefaultFrameDelayMs);
          }
        }
        delays.push_back(frameDelay);
        frames.push_back(std::move(*parsed));
      }
      if (!ok) {
        continue;
      }
      Definition definition;
      if (frames.size() == 1) {
        definition.svg = std::move(frames.front());
      } else {
        definition.svg = frames.front();
        definition.frames = std::move(frames);
        definition.frameDelaysMs = std::move(delays);
      }
      addDefinition(name, std::move(definition));
    }
  }

  void SvgCursorTheme::loadThemeToml(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
      if (ec) {
        kLog.warn("cannot check cursor theme metadata '{}': {}", path.string(), ec.message());
      }
      return;
    }
    toml::table parsed;
    try {
      const auto data = loadMetadata(path);
      if (!data) {
        return;
      }
      parsed = toml::parse(*data, path.string());
    } catch (const toml::parse_error& error) {
      kLog.warn("ignoring invalid {}: {}", path.string(), error.description());
      return;
    }
    if (const auto* themeTable = parsed.get_as<toml::table>("theme")) {
      double x = 0, y = 0;
      if (parseHotspotPair(*themeTable, x, y)) {
        m_defaultHotspotX = x;
        m_defaultHotspotY = y;
        m_hasDefaultHotspot = true;
      } else if (themeTable->get("hotspot_x") != nullptr || themeTable->get("hotspot_y") != nullptr) {
        kLog.warn("ignoring invalid default hotspot in {}", path.string());
      }
    }
    const auto* cursors = parsed.get_as<toml::table>("cursor");
    if (cursors == nullptr) {
      return;
    }
    if (cursors->size() > SvgCursorLimits::cursorNames) {
      throw ThemeLimit("cursor names in metadata");
    }
    const std::filesystem::path themeDir = path.parent_path();
    for (const auto& [key, node] : *cursors) {
      const auto* entry = node.as_table();
      if (entry == nullptr) {
        continue;
      }
      const std::string name{key.str()};
      auto it = m_definitions.find(name);

      double x = 0, y = 0;
      const bool hasHotspotKeys = entry->get("hotspot_x") != nullptr || entry->get("hotspot_y") != nullptr;
      if (hasHotspotKeys && !parseHotspotPair(*entry, x, y)) {
        kLog.warn("ignoring invalid hotspot for cursor '{}' in {}", name, path.string());
        continue;
      }

      if (entry->get("frames") != nullptr) {
        // Animated cursors may exist only in theme.toml (no <name>.svg).
        std::vector<SvgCursorSource> frames;
        std::vector<int> delays;
        if (const auto* array = entry->get_as<toml::array>("frames")) {
          accountFrames(array->size());
        }
        if (!loadFrames(
                [this](const std::filesystem::path& file) { return loadSource(file); }, *entry, themeDir, frames, delays
            )) {
          kLog.warn("ignoring invalid frames for cursor '{}' in {}", name, path.string());
          continue;
        }
        Definition definition;
        // The static `svg` member is unused for animated cursors; seed it with
        // the first frame so the struct stays valid.
        definition.svg = frames.front();
        definition.frames = std::move(frames);
        definition.frameDelaysMs = std::move(delays);
        if (hasHotspotKeys) {
          definition.hotspotX = x;
          definition.hotspotY = y;
          definition.hasHotspot = true;
        }
        addDefinition(name, std::move(definition));
        continue;
      }

      if (it == m_definitions.end()) {
        continue;
      }
      if (hasHotspotKeys) {
        it->second.hotspotX = x;
        it->second.hotspotY = y;
        it->second.hasHotspot = true;
      }
    }
  }

  const SvgCursorTheme::Definition*
  SvgCursorTheme::definitionFor(std::string_view name, double& hotspotX, double& hotspotY) const {
    auto it = m_definitions.find(std::string(name));
    if (it == m_definitions.end()) {
      return nullptr;
    }
    const Definition& definition = it->second;
    if (definition.hasHotspot) {
      hotspotX = definition.hotspotX;
      hotspotY = definition.hotspotY;
    } else if (definition.svg.nominalSize > 0) {
      hotspotX = 0;
      hotspotY = 0;
    } else if (m_hasDefaultHotspot) {
      hotspotX = m_defaultHotspotX;
      hotspotY = m_defaultHotspotY;
    } else {
      return nullptr;
    }
    return &definition;
  }

  std::optional<SvgCursorTheme::Image>
  SvgCursorTheme::cachedRender(const SvgCursorSource& svg, int pixelWidth, int pixelHeight) {
    const RenderKey key{svg.data.get(), pixelWidth, pixelHeight};
    if (auto found = m_cache.find(key); found != m_cache.end()) {
      found->second.lastUse = ++m_cacheClock;
      return found->second.image;
    }
    wlr_buffer* buffer = renderSvg(*m_worker, svg, pixelWidth, pixelHeight);
    if (buffer == nullptr) {
      return std::nullopt;
    }
    Image rendered;
    rendered.buffer = std::shared_ptr<wlr_buffer>(buffer, wlr_buffer_drop);
    rendered.cacheId = ++m_cacheClock;
    rendered.pixelWidth = pixelWidth;
    rendered.pixelHeight = pixelHeight;
    const size_t bytes = static_cast<size_t>(pixelWidth) * pixelHeight * 4;
    // Prepare the candidate first: a failed render must not evict good pixels.
    // Values held by consumers retain their own buffer ownership after eviction.
    while (!m_cache.empty()
           && (m_cache.size() >= SvgCursorLimits::cacheEntries || bytes > SvgCursorLimits::cacheBytes - m_cacheBytes)) {
      const auto oldest = std::ranges::min_element(m_cache, [](const auto& a, const auto& b) {
        return a.second.lastUse < b.second.lastUse;
      });
      m_cacheBytes -= oldest->second.bytes;
      m_cache.erase(oldest);
    }
    m_cache.emplace(key, CachedImage{rendered, bytes, ++m_cacheClock});
    m_cacheBytes += bytes;
    return rendered;
  }

  const SvgCursorSource* SvgCursorTheme::frameSvg(const Definition& definition, int frame) {
    if (definition.frames.empty()) {
      return &definition.svg;
    }
    const int count = static_cast<int>(definition.frames.size());
    return &definition.frames[std::clamp(frame, 0, count - 1)];
  }

  std::optional<SvgCursorTheme::Image> SvgCursorTheme::image(std::string_view name, int logicalSize) {
    return imageFrame(name, logicalSize, 0);
  }

  std::optional<SvgCursorTheme::Image> SvgCursorTheme::imageFrame(std::string_view name, int logicalSize, int frame) {
    if (logicalSize <= 0) {
      return std::nullopt;
    }
    double hotspotX = 0, hotspotY = 0;
    const Definition* definition = definitionFor(name, hotspotX, hotspotY);
    if (definition == nullptr) {
      return std::nullopt;
    }
    const SvgCursorSource* svg = frameSvg(*definition, frame);
    if (svg == nullptr) {
      return std::nullopt;
    }

    const auto dimensions = logicalDimensions(*svg, logicalSize);
    if (!dimensions) {
      return std::nullopt;
    }
    const auto [width, height] = *dimensions;
    const double longest = std::max(width, height);
    const double widthRatio = width / longest;
    const double heightRatio = height / longest;
    const double targetHeight = height * kSupersample;
    const double pixels = targetHeight >= kMaxPixels * heightRatio ? kMaxPixels : targetHeight / heightRatio;
    const int pixelWidth = std::max(1, static_cast<int>(std::lround(widthRatio * pixels)));
    const int pixelHeight = std::max(1, static_cast<int>(std::lround(heightRatio * pixels)));
    auto image = cachedRender(*svg, pixelWidth, pixelHeight);
    if (!image) {
      return std::nullopt;
    }

    // Recompute per-call fields that depend on logicalSize; buffer and pixel
    // dims are cached, hotspot/scale are cheap.
    image->scale = static_cast<float>(pixelHeight / height);
    const double logicalWidth = pixelWidth * height / pixelHeight;
    const double logicalHeight = height;
    if (svg->nominalSize > 0 && !definition->hasHotspot) {
      hotspotX = std::floor(svg->hotspotX * (logicalSize / svg->nominalSize));
      hotspotY = std::floor(svg->hotspotY * (logicalSize / svg->nominalSize));
    } else {
      hotspotX = std::round(hotspotX * logicalWidth);
      hotspotY = std::round(hotspotY * logicalHeight);
    }
    const double maxHotspotX =
        std::clamp(std::floor(logicalWidth) - 1, 0.0, double{std::numeric_limits<int32_t>::max()});
    const double maxHotspotY =
        std::clamp(std::floor(logicalHeight) - 1, 0.0, double{std::numeric_limits<int32_t>::max()});
    image->hotspotX = static_cast<int32_t>(std::clamp(hotspotX, 0.0, maxHotspotX));
    image->hotspotY = static_cast<int32_t>(std::clamp(hotspotY, 0.0, maxHotspotY));

    const int frameCount = definition->frames.empty() ? 1 : static_cast<int>(definition->frames.size());
    image->frame = std::clamp(frame, 0, frameCount - 1);
    image->frameCount = frameCount;
    image->frameDelayMs = 0;
    if (frameCount > 1) {
      image->frameDelayMs = image->frame < static_cast<int>(definition->frameDelaysMs.size())
          ? std::max(0, definition->frameDelaysMs[image->frame])
          : kDefaultFrameDelayMs;
    }
    return image;
  }

  std::optional<SvgCursorTheme::Image> SvgCursorTheme::xwaylandImage(std::string_view name, int size) {
    if (size <= 0) {
      return std::nullopt;
    }
    double hotspotX = 0, hotspotY = 0;
    const Definition* definition = definitionFor(name, hotspotX, hotspotY);
    const SvgCursorSource* svg = definition != nullptr ? frameSvg(*definition, 0) : nullptr;
    if (svg == nullptr) {
      return std::nullopt;
    }
    const auto dimensions = logicalDimensions(*svg, size);
    if (!dimensions) {
      return std::nullopt;
    }
    const auto [width, height] = *dimensions;
    const int pixelHeight = std::max(1, static_cast<int>(std::lround(height)));
    const int pixelWidth = std::max(1, static_cast<int>(std::lround(width)));
    const auto cached = cachedRender(*svg, pixelWidth, pixelHeight);
    if (!cached) {
      return std::nullopt;
    }
    Image image = *cached;
    image.scale = 1.0F;
    if (svg->nominalSize > 0 && !definition->hasHotspot) {
      hotspotX = std::floor(svg->hotspotX * (size / svg->nominalSize));
      hotspotY = std::floor(svg->hotspotY * (size / svg->nominalSize));
    } else {
      hotspotX = std::round(hotspotX * pixelWidth);
      hotspotY = std::round(hotspotY * pixelHeight);
    }
    image.hotspotX = static_cast<int32_t>(std::clamp(hotspotX, 0.0, static_cast<double>(pixelWidth - 1)));
    image.hotspotY = static_cast<int32_t>(std::clamp(hotspotY, 0.0, static_cast<double>(pixelHeight - 1)));
    return image;
  }

} // namespace umbriel
