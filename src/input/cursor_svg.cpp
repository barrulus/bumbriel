#include "input/cursor_svg.h"

// clang-format off
#include <cairo.h>
#include <librsvg/rsvg.h>
// clang-format on

#include "core/log.h"
#include "scene/cairo_buffer.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>
#include <optional>
#include <sstream>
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

    std::optional<SvgCursorSource> loadSvg(const std::filesystem::path& file, bool scalable = false) {
      std::ifstream in(file, std::ios::binary);
      if (!in) {
        kLog.warn("cannot open cursor SVG '{}'", file.string());
        return std::nullopt;
      }
      std::ostringstream contents;
      contents << in.rdbuf();
      if (in.bad()) {
        kLog.warn("cannot read cursor SVG '{}'", file.string());
        return std::nullopt;
      }
      const std::string data = contents.str();
      GError* error = nullptr;
      RsvgHandle* raw = rsvg_handle_new_from_data(reinterpret_cast<const guint8*>(data.data()), data.size(), &error);
      if (raw == nullptr) {
        kLog.warn(
            "cannot parse cursor SVG '{}': {}", file.string(), error != nullptr ? error->message : "unknown error"
        );
        if (error != nullptr) {
          g_error_free(error);
        }
        return std::nullopt;
      }
      SvgCursorSource svg;
      svg.handle = std::shared_ptr<RsvgHandle>(raw, [](RsvgHandle* handle) { g_object_unref(handle); });
      rsvg_handle_set_dpi(raw, 96);
      gboolean hasViewBox = false;
      RsvgRectangle viewBox{};
      rsvg_handle_get_intrinsic_dimensions(raw, nullptr, nullptr, nullptr, nullptr, &hasViewBox, &viewBox);
      // Scalable theme metadata describes the SVG canvas, not its viewBox.
      if (!scalable || !rsvg_handle_get_intrinsic_size_in_pixels(raw, &svg.width, &svg.height)) {
        if (hasViewBox) {
          svg.width = viewBox.width;
          svg.height = viewBox.height;
        } else if (!rsvg_handle_get_intrinsic_size_in_pixels(raw, &svg.width, &svg.height)) {
          kLog.warn("cursor SVG '{}' has no usable dimensions", file.string());
          return std::nullopt;
        }
      }
      if (!std::isfinite(svg.width) || !std::isfinite(svg.height) || svg.width <= 0 || svg.height <= 0) {
        kLog.warn("cursor SVG '{}' has invalid dimensions", file.string());
        return std::nullopt;
      }
      return svg;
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
    bool loadFrames(
        const toml::table& entry, const std::filesystem::path& themeDir, std::vector<SvgCursorSource>& frames,
        std::vector<int>& delays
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
        auto parsed = loadSvg(file);
        if (!parsed) {
          kLog.warn("ignoring unparseable cursor frame '{}'", file.string());
          return false;
        }
        frames.push_back(std::move(*parsed));
      }
      if (const toml::node* delaysNode = entry.get("delays"); delaysNode != nullptr) {
        if (const auto* delaysArray = delaysNode->as_array()) {
          for (const toml::node& node : *delaysArray) {
            if (const auto delay = node.value<int>()) {
              delays.push_back(std::max(0, *delay));
            }
          }
        }
      }
      return true;
    }

    wlr_buffer* renderSvg(const SvgCursorSource& svg, int pixelWidth, int pixelHeight) {
      cairo_surface_t* surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, pixelWidth, pixelHeight);
      if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
        kLog.warn("cannot create SVG cursor surface: {}", cairo_status_to_string(cairo_surface_status(surface)));
        cairo_surface_destroy(surface);
        return nullptr;
      }
      cairo_t* cr = cairo_create(surface);
      const RsvgRectangle viewport{0, 0, static_cast<double>(pixelWidth), static_cast<double>(pixelHeight)};
      GError* error = nullptr;
      const bool rendered = rsvg_handle_render_document(svg.handle.get(), cr, &viewport, &error);
      const cairo_status_t status = cairo_status(cr);
      cairo_destroy(cr);
      if (!rendered || status != CAIRO_STATUS_SUCCESS) {
        kLog.warn("cannot render SVG cursor: {}", error != nullptr ? error->message : cairo_status_to_string(status));
        if (error != nullptr) {
          g_error_free(error);
        }
        cairo_surface_destroy(surface);
        return nullptr;
      }
      return createCairoBuffer(surface);
    }

  } // namespace

  SvgCursorTheme::SvgCursorTheme(std::string_view directory) {
    const std::filesystem::path dir{directory};
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) {
      kLog.warn("cursor theme '{}' is not a directory", directory);
      return;
    }
    m_loaded = true;

    // KDE/GNOME cursors_scalable layout: <theme>/cursors_scalable/<name>/
    // with SVG frames plus a metadata.json. When present it is the theme's
    // cursor source; the flat <name>.svg scan below covers Umbriel-native
    // themes. theme.toml still applies on top for hotspot overrides.
    const std::filesystem::path scalableDir = dir / "cursors_scalable";
    if (std::filesystem::is_directory(scalableDir, ec)) {
      loadScalableTheme(scalableDir);
    } else {
      for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (ec) {
          kLog.warn("cannot list cursor theme '{}': {}", directory, ec.message());
          return;
        }
        if (!entry.is_regular_file(ec) || entry.path().extension() != ".svg") {
          continue;
        }
        auto parsed = loadSvg(entry.path());
        if (!parsed) {
          kLog.warn("ignoring unparseable cursor SVG '{}'", entry.path().string());
          continue;
        }
        Definition definition;
        definition.svg = std::move(*parsed);
        m_definitions[entry.path().stem().string()] = std::move(definition);
      }
    }

    loadThemeToml(dir / "theme.toml");

    // Real-world themes frequently omit `default`; left_ptr is the arrow every
    // theme must have, so alias it rather than falling back to Xcursor.
    if (!m_definitions.contains("default") && m_definitions.contains("left_ptr")) {
      m_definitions["default"] = m_definitions["left_ptr"];
    }

    if (m_definitions.empty()) {
      kLog.warn("cursor theme '{}' contains no usable SVG cursors", directory);
    }
  }

  SvgCursorTheme::~SvgCursorTheme() {
    for (auto& [name, sizes] : m_cache) {
      for (auto& [key, image] : sizes) {
        if (image.buffer != nullptr) {
          wlr_buffer_drop(image.buffer);
        }
      }
    }
  }

  void SvgCursorTheme::loadScalableTheme(const std::filesystem::path& dir) {
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
      if (ec) {
        kLog.warn("cannot list scalable cursor theme '{}': {}", dir.string(), ec.message());
        return;
      }
      // is_directory() follows symlinks, so aliased cursor dirs resolve here.
      if (!entry.is_directory(ec)) {
        continue;
      }
      const std::string name = entry.path().filename().string();
      std::ifstream metaIn(entry.path() / "metadata.json");
      if (!metaIn) {
        kLog.warn("scalable cursor '{}' has no metadata.json", name);
        continue;
      }
      const auto meta = nlohmann::json::parse(metaIn, nullptr, false);
      if (meta.is_discarded() || !meta.is_array() || meta.empty()) {
        kLog.warn("scalable cursor '{}' has invalid metadata.json", name);
        continue;
      }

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
        auto parsed = loadSvg(file, true);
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
      m_definitions[name] = std::move(definition);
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
      parsed = toml::parse_file(path.string());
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
        if (!loadFrames(*entry, themeDir, frames, delays)) {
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
        m_definitions[name] = std::move(definition);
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

  SvgCursorTheme::Image* SvgCursorTheme::cachedRender(
      const SvgCursorSource& svg, const std::string& name, int frame, int pixelWidth, int pixelHeight
  ) {
    auto& sizes = m_cache[name];
    const RenderKey key{frame, pixelWidth, pixelHeight};
    auto it = sizes.find(key);
    if (it == sizes.end()) {
      wlr_buffer* buffer = renderSvg(svg, pixelWidth, pixelHeight);
      if (buffer == nullptr) {
        return nullptr;
      }
      Image rendered;
      rendered.buffer = buffer;
      rendered.pixelWidth = pixelWidth;
      rendered.pixelHeight = pixelHeight;
      it = sizes.emplace(key, rendered).first;
    }
    return &it->second;
  }

  const SvgCursorSource* SvgCursorTheme::frameSvg(const Definition& definition, int frame) {
    if (definition.frames.empty()) {
      return &definition.svg;
    }
    const int count = static_cast<int>(definition.frames.size());
    return &definition.frames[std::clamp(frame, 0, count - 1)];
  }

  const SvgCursorTheme::Image* SvgCursorTheme::image(std::string_view name, int logicalSize) {
    return imageFrame(name, logicalSize, 0);
  }

  const SvgCursorTheme::Image* SvgCursorTheme::imageFrame(std::string_view name, int logicalSize, int frame) {
    if (logicalSize <= 0) {
      return nullptr;
    }
    double hotspotX = 0, hotspotY = 0;
    const Definition* definition = definitionFor(name, hotspotX, hotspotY);
    if (definition == nullptr) {
      return nullptr;
    }
    const SvgCursorSource* svg = frameSvg(*definition, frame);
    if (svg == nullptr) {
      return nullptr;
    }

    const auto dimensions = logicalDimensions(*svg, logicalSize);
    if (!dimensions) {
      return nullptr;
    }
    const auto [width, height] = *dimensions;
    const double longest = std::max(width, height);
    const double widthRatio = width / longest;
    const double heightRatio = height / longest;
    const double targetHeight = height * kSupersample;
    const double pixels = targetHeight >= kMaxPixels * heightRatio ? kMaxPixels : targetHeight / heightRatio;
    const int pixelWidth = std::max(1, static_cast<int>(std::lround(widthRatio * pixels)));
    const int pixelHeight = std::max(1, static_cast<int>(std::lround(heightRatio * pixels)));
    Image* image = cachedRender(*svg, std::string(name), frame, pixelWidth, pixelHeight);
    if (image == nullptr) {
      return nullptr;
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
    const Image* cached = cachedRender(*svg, std::string(name), 0, pixelWidth, pixelHeight);
    if (cached == nullptr) {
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
