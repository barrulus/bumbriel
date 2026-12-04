#include "check.h"
#include "input/cursor_svg.h"

extern "C" {
#include <wlr/types/wlr_buffer.h>
}

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>

namespace {

  void writeFile(const std::filesystem::path& path, std::string_view contents) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << contents;
  }

  std::filesystem::path makeThemeDir(const std::string& name) {
    std::string pattern =
        (std::filesystem::temp_directory_path() / ("umbriel-cursor-svg-test-" + name + "-XXXXXX")).string();
    if (mkdtemp(pattern.data()) == nullptr) {
      throw std::runtime_error("could not create SVG cursor test directory");
    }
    return pattern;
  }

  constexpr std::string_view kFrameSvg =
      R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24"><rect width="24" height="24" fill="#000"/></svg>)svg";

  uint32_t pixelAt(wlr_buffer* buffer, int x, int y) {
    void* data = nullptr;
    uint32_t format = 0;
    size_t stride = 0;
    if (!wlr_buffer_begin_data_ptr_access(buffer, WLR_BUFFER_DATA_PTR_ACCESS_READ, &data, &format, &stride)) {
      CHECK(false);
      return 0;
    }
    const auto* row = reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(data) + y * stride);
    const uint32_t pixel = row[x];
    wlr_buffer_end_data_ptr_access(buffer);
    return pixel;
  }

  int alphaAt(wlr_buffer* buffer, int x, int y) { return static_cast<int>(pixelAt(buffer, x, y) >> 24); }

} // namespace

UMBRIEL_TEST(cursorSvgThemeUnionsClipShapesAndIntersectsNestedClips) {
  const auto dir = makeThemeDir("clip-union");
  writeFile(dir / "theme.toml", "[theme]\nhotspot_x = 0\nhotspot_y = 0\n");
  writeFile(dir / "left_ptr.svg", R"svg(
    <svg viewBox="0 0 24 24">
      <defs>
        <clipPath id="union">
          <rect x="2" y="2" width="6" height="16" transform="translate(2 0)"/>
          <rect x="12" y="2" width="6" height="16"/>
        </clipPath>
        <clipPath id="limit"><rect x="0" y="0" width="24" height="12"/></clipPath>
      </defs>
      <g opacity="0.5" clip-path="url(#limit)"><rect width="24" height="24" clip-path="url(#union)"/></g>
    </svg>)svg");
  umbriel::SvgCursorTheme theme(dir.string());
  const auto* image = theme.image("left_ptr", 24);
  CHECK(image != nullptr);
  if (image != nullptr) {
    CHECK_NEAR(alphaAt(image->buffer, 5 * 4, 5 * 4), 128, 1);
    CHECK_NEAR(alphaAt(image->buffer, 14 * 4, 5 * 4), 128, 1);
    CHECK_EQ(alphaAt(image->buffer, 11 * 4, 5 * 4), 0);
    CHECK_EQ(alphaAt(image->buffer, 5 * 4, 15 * 4), 0);
  }
  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgThemeClipPreservesEvenOddFillRule) {
  const auto dir = makeThemeDir("clip-fill-rules");
  writeFile(dir / "theme.toml", "[theme]\nhotspot_x = 0\nhotspot_y = 0\n");
  writeFile(dir / "left_ptr.svg", R"svg(
    <svg viewBox="0 0 24 24">
      <defs><clipPath id="c">
        <path clip-rule="evenodd" d="M1 1 H13 V13 H1 Z M4 4 H10 V10 H4 Z"/>
      </clipPath></defs>
      <g transform="translate(2 2)" clip-path="url(#c)"><rect width="20" height="20"/></g>
    </svg>)svg");
  umbriel::SvgCursorTheme theme(dir.string());
  const auto* image = theme.image("left_ptr", 24);
  CHECK(image != nullptr);
  if (image != nullptr) {
    CHECK_EQ(alphaAt(image->buffer, 4 * 4, 4 * 4), 255);
    CHECK_EQ(alphaAt(image->buffer, 7 * 4, 7 * 4), 0);
    CHECK_EQ(alphaAt(image->buffer, 14 * 4, 7 * 4), 255);
  }
  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgThemeCompositesGroupAndShapeOpacity) {
  const auto dir = makeThemeDir("opacity-compositing");
  writeFile(dir / "theme.toml", "[theme]\nhotspot_x = 0\nhotspot_y = 0\n");
  writeFile(dir / "left_ptr.svg", R"svg(
    <svg viewBox="0 0 24 24">
      <g opacity="0.5">
        <rect x="1" y="1" width="10" height="10" fill="red"/>
        <rect x="6" y="1" width="10" height="10" fill="blue"/>
        <g opacity="0.5"><rect x="1" y="14" width="8" height="8"/></g>
      </g>
      <rect x="17" y="3" width="4" height="4" fill="black" stroke="black" stroke-width="4" opacity="0.5"/>
    </svg>)svg");
  umbriel::SvgCursorTheme theme(dir.string());
  const auto* image = theme.image("left_ptr", 24);
  CHECK(image != nullptr);
  if (image != nullptr) {
    CHECK_NEAR(alphaAt(image->buffer, 3 * 4, 4 * 4), 128, 1);
    CHECK_NEAR(alphaAt(image->buffer, 8 * 4, 4 * 4), 128, 1);
    CHECK_EQ(pixelAt(image->buffer, 8 * 4, 4 * 4) & 0x00ffffffU, 0x00000080U);
    CHECK_NEAR(alphaAt(image->buffer, 4 * 4, 17 * 4), 64, 1);
    CHECK_NEAR(alphaAt(image->buffer, 18 * 4, 4 * 4), 128, 1);
  }
  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgThemeRendersGradientsAndUse) {
  const auto dir = makeThemeDir("gradient-use");
  writeFile(dir / "theme.toml", "[theme]\nhotspot_x = 0\nhotspot_y = 0\n");
  writeFile(dir / "left_ptr.svg", R"svg(
    <svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">
      <defs>
        <linearGradient id="gradient"><stop stop-color="red"/><stop offset="1" stop-color="blue"/></linearGradient>
        <rect id="shape" width="24" height="24" fill="url(#gradient)"/>
      </defs>
      <use href="#shape"/>
    </svg>)svg");
  umbriel::SvgCursorTheme theme(dir.string());
  const auto* image = theme.image("left_ptr", 24);
  CHECK(image != nullptr);
  if (image != nullptr) {
    const uint32_t left = pixelAt(image->buffer, 2 * 4, 12 * 4);
    const uint32_t right = pixelAt(image->buffer, 21 * 4, 12 * 4);
    CHECK_EQ(left >> 24, 255U);
    CHECK(((left >> 16) & 255U) > (left & 255U));
    CHECK((right & 255U) > ((right >> 16) & 255U));
  }
  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgThemeRendersGaussianBlurFilter) {
  const auto dir = makeThemeDir("filter-blur");
  writeFile(dir / "theme.toml", "[theme]\nhotspot_x = 0\nhotspot_y = 0\n");
  writeFile(dir / "left_ptr.svg", R"svg(
    <svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">
      <defs><filter id="blur" x="-100%" y="-100%" width="300%" height="300%">
        <feGaussianBlur stdDeviation="2"/>
      </filter></defs>
      <rect x="8" y="8" width="8" height="8" fill="red" filter="url(#blur)"/>
    </svg>)svg");
  umbriel::SvgCursorTheme theme(dir.string());
  const auto* image = theme.image("left_ptr", 24);
  CHECK(image != nullptr);
  if (image != nullptr) {
    const int outside = alphaAt(image->buffer, 6 * 4, 12 * 4);
    const int center = alphaAt(image->buffer, 12 * 4, 12 * 4);
    CHECK(outside > 0);
    CHECK(outside < center);
    CHECK(center < 255);
    CHECK_EQ(alphaAt(image->buffer, 0, 0), 0);
  }
  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgThemeRejectsInvalidOrDimensionlessFiles) {
  const auto dir = makeThemeDir("invalid");
  writeFile(dir / "theme.toml", "[theme]\nhotspot_x = 0\nhotspot_y = 0\n");
  writeFile(dir / "broken.svg", "<svg><rect");
  writeFile(dir / "dimensionless.svg", R"svg(<svg xmlns="http://www.w3.org/2000/svg"><rect/></svg>)svg");
  writeFile(dir / "sized.svg", R"svg(
    <svg xmlns="http://www.w3.org/2000/svg" width="32" height="16"><rect width="32" height="16"/></svg>)svg");
  umbriel::SvgCursorTheme theme(dir.string());
  CHECK(theme.image("broken", 24) == nullptr);
  CHECK(theme.image("dimensionless", 24) == nullptr);
  const auto* image = theme.image("sized", 24);
  CHECK(image != nullptr);
  if (image != nullptr) {
    CHECK_EQ(image->pixelWidth, 192);
    CHECK_EQ(image->pixelHeight, 96);
    CHECK_EQ(alphaAt(image->buffer, 96, 48), 255);
  }
  const auto xwayland = theme.xwaylandImage("sized", 24);
  CHECK(xwayland.has_value());
  if (xwayland) {
    CHECK_EQ(xwayland->pixelWidth, 48);
    CHECK_EQ(xwayland->pixelHeight, 24);
  }
  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgThemeOmitsArcWithIdenticalEndpoints) {
  const auto dir = makeThemeDir("degenerate-arc");
  writeFile(dir / "theme.toml", "[theme]\nhotspot_x = 0\nhotspot_y = 0\n");
  writeFile(dir / "arc.svg", R"svg(
    <svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">
      <path d="M2 2 A3 2 0 0 1 2 2 L20 2 L20 20 Z"/>
    </svg>)svg");
  writeFile(dir / "reference.svg", R"svg(
    <svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">
      <path d="M2 2 L20 2 L20 20 Z"/>
    </svg>)svg");
  umbriel::SvgCursorTheme theme(dir.string());
  const auto* arc = theme.image("arc", 24);
  const auto* reference = theme.image("reference", 24);
  CHECK(arc != nullptr);
  CHECK(reference != nullptr);
  if (arc != nullptr && reference != nullptr) {
    for (int y = 0; y < 96; ++y) {
      for (int x = 0; x < 96; ++x) {
        CHECK_EQ(pixelAt(arc->buffer, x, y), pixelAt(reference->buffer, x, y));
      }
    }
  }
  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgThemeStaticCursor) {
  const auto dir = makeThemeDir("static");
  writeFile(dir / "left_ptr.svg", kFrameSvg);
  writeFile(dir / "theme.toml", "[cursor.left_ptr]\nhotspot_x = 0.5\nhotspot_y = 0.5\n");

  umbriel::SvgCursorTheme theme(dir.string());
  CHECK(theme.valid());
  const auto* image = theme.image("left_ptr", 24);
  CHECK(image != nullptr);
  CHECK_EQ(image->frameCount, 1);
  CHECK_EQ(image->frameDelayMs, 0);
  CHECK_EQ(image->pixelHeight, 96); // 24 logical * 4x supersample
  CHECK(theme.image("missing", 24) == nullptr);

  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgThemeRejectsNonFiniteHotspots) {
  const auto dir = makeThemeDir("nonfinite-hotspots");
  writeFile(dir / "left_ptr.svg", kFrameSvg);

  writeFile(dir / "theme.toml", "[theme]\nhotspot_x = nan\nhotspot_y = 0.0\n");
  umbriel::SvgCursorTheme invalidX(dir.string());
  CHECK(invalidX.image("left_ptr", 24) == nullptr);
  CHECK(!invalidX.xwaylandImage("left_ptr", 24));

  writeFile(dir / "theme.toml", "[theme]\nhotspot_x = 0.0\nhotspot_y = nan\n");
  umbriel::SvgCursorTheme invalidY(dir.string());
  CHECK(invalidY.image("left_ptr", 24) == nullptr);
  CHECK(!invalidY.xwaylandImage("left_ptr", 24));

  writeFile(
      dir / "theme.toml",
      "[theme]\nhotspot_x = 0.25\nhotspot_y = 0.5\n"
      "[cursor.left_ptr]\nhotspot_x = nan\nhotspot_y = 0.0\n"
  );
  umbriel::SvgCursorTheme invalidOverride(dir.string());
  const auto* image = invalidOverride.image("left_ptr", 24);
  CHECK(image != nullptr);
  if (image != nullptr) {
    CHECK_EQ(image->hotspotX, 6);
    CHECK_EQ(image->hotspotY, 12);
  }
  const auto xwayland = invalidOverride.xwaylandImage("left_ptr", 24);
  CHECK(xwayland.has_value());
  if (xwayland) {
    CHECK_EQ(xwayland->hotspotX, 6);
    CHECK_EQ(xwayland->hotspotY, 12);
  }
  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgThemeScalesFromLogicalSizeRatherThanViewBox) {
  const auto dir = makeThemeDir("logical-size");
  writeFile(dir / "theme.toml", "[theme]\nhotspot_x = 0.5\nhotspot_y = 0.5\n");
  writeFile(
      dir / "small.svg",
      R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1 1"><rect width="1" height="1"/></svg>)svg"
  );
  writeFile(
      dir / "wide.svg",
      R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 2 1"><rect width="2" height="1"/></svg>)svg"
  );

  umbriel::SvgCursorTheme theme(dir.string());
  const auto* small = theme.image("small", 24);
  CHECK(small != nullptr);
  if (small != nullptr) {
    CHECK_EQ(small->pixelWidth, 96);
    CHECK_EQ(small->pixelHeight, 96);
    CHECK_EQ(small->hotspotX, 12);
  }
  const auto* larger = theme.image("small", 48);
  CHECK(larger != nullptr);
  if (larger != nullptr) {
    CHECK_EQ(larger->pixelHeight, 192);
    CHECK_EQ(larger->hotspotX, 24);
  }
  const auto* capped = theme.image("small", 512);
  CHECK(capped != nullptr);
  if (capped != nullptr) {
    CHECK_EQ(capped->pixelHeight, 256);
    CHECK_EQ(capped->hotspotX, 256);
  }
  const auto* wide = theme.image("wide", 48);
  CHECK(wide != nullptr);
  if (wide != nullptr) {
    CHECK_EQ(wide->pixelWidth, 256);
    CHECK_EQ(wide->pixelHeight, 128);
    CHECK_EQ(wide->hotspotX, 48);
    CHECK_EQ(wide->hotspotY, 24);
  }
  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgThemeKeepsEdgeHotspotsAtCappedSizes) {
  const auto dir = makeThemeDir("edge-hotspot");
  writeFile(dir / "arrow.svg", kFrameSvg);
  writeFile(dir / "theme.toml", "[theme]\nhotspot_x = 1.0\nhotspot_y = 1.0\n");
  const auto cursor = dir / "cursors_scalable" / "left_ptr";
  writeFile(cursor / "arrow.svg", kFrameSvg);
  writeFile(
      cursor / "metadata.json", R"json([{"filename":"arrow.svg","nominal_size":24,"hotspot_x":24,"hotspot_y":24}])json"
  );

  umbriel::SvgCursorTheme scalable(dir.string());
  const auto* image = scalable.image("left_ptr", 65);
  CHECK(image != nullptr);
  if (image != nullptr) {
    CHECK_EQ(image->hotspotX, 64);
    CHECK_EQ(image->hotspotY, 64);
  }
  std::filesystem::remove_all(dir / "cursors_scalable");
  umbriel::SvgCursorTheme flat(dir.string());
  image = flat.image("arrow", 65);
  CHECK(image != nullptr);
  if (image != nullptr) {
    CHECK_EQ(image->hotspotX, 64);
    CHECK_EQ(image->hotspotY, 64);
  }
  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgThemeFrameSequence) {
  const auto dir = makeThemeDir("frames");
  writeFile(dir / "spin" / "f0.svg", kFrameSvg);
  writeFile(dir / "spin" / "f1.svg", kFrameSvg);
  writeFile(
      dir / "theme.toml",
      "[cursor.spin]\n"
      "hotspot_x = 0.25\nhotspot_y = 0.75\n"
      "frames = [\"spin/f0.svg\", \"spin/f1.svg\"]\n"
      "delays = [50, 150]\n"
  );

  umbriel::SvgCursorTheme theme(dir.string());
  CHECK(theme.valid());

  const auto* first = theme.image("spin", 24);
  CHECK(first != nullptr);
  CHECK_EQ(first->frameCount, 2);
  CHECK_EQ(first->frame, 0);
  CHECK_EQ(first->frameDelayMs, 50);

  const auto* second = theme.imageFrame("spin", 24, 1);
  CHECK(second != nullptr);
  CHECK_EQ(second->frame, 1);
  CHECK_EQ(second->frameDelayMs, 150);
  CHECK(second->buffer != first->buffer); // distinct frame renders

  // Out-of-range frames clamp; hotspot is shared across frames.
  const auto* clamped = theme.imageFrame("spin", 24, 99);
  CHECK(clamped != nullptr);
  CHECK_EQ(clamped->frame, 1);
  CHECK_EQ(clamped->hotspotX, first->hotspotX);

  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgThemeRejectsBadFrames) {
  const auto dir = makeThemeDir("badframes");
  writeFile(dir / "f0.svg", kFrameSvg);
  // Traversal and missing files must not load.
  writeFile(
      dir / "theme.toml",
      "[cursor.evil]\n"
      "hotspot_x = 0\nhotspot_y = 0\n"
      "frames = [\"f0.svg\", \"../outside.svg\"]\n"
  );

  umbriel::SvgCursorTheme theme(dir.string());
  CHECK(theme.valid());
  CHECK(theme.image("evil", 24) == nullptr);

  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgThemeFrameDefaultDelay) {
  const auto dir = makeThemeDir("defaultdelay");
  writeFile(dir / "f0.svg", kFrameSvg);
  writeFile(dir / "f1.svg", kFrameSvg);
  writeFile(
      dir / "theme.toml",
      "[theme]\nhotspot_x = 0\nhotspot_y = 0\n"
      "[cursor.spin]\n"
      "frames = [\"f0.svg\", \"f1.svg\"]\n"
  );

  umbriel::SvgCursorTheme theme(dir.string());
  const auto* image = theme.image("spin", 24);
  CHECK(image != nullptr);
  CHECK_EQ(image->frameCount, 2);
  CHECK_EQ(image->frameDelayMs, 100); // kDefaultFrameDelayMs

  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgThemeScalableLayout) {
  const auto dir = makeThemeDir("scalable");
  // KDE/GNOME cursors_scalable layout: <theme>/cursors_scalable/<name>/ with
  // SVG frames and a metadata.json hotspot in nominal-size pixels.
  writeFile(dir / "cursors_scalable" / "left_ptr" / "left_ptr.svg", kFrameSvg);
  writeFile(
      dir / "cursors_scalable" / "left_ptr" / "metadata.json",
      R"json([{"filename": "left_ptr.svg", "hotspot_x": 2, "hotspot_y": 2, "nominal_size": 24}])json"
  );
  // Alias via symlink, as KDE themes provide for alternate names.
  std::filesystem::create_directory_symlink(
      dir / "cursors_scalable" / "left_ptr", dir / "cursors_scalable" / "default"
  );
  writeFile(dir / "cursors_scalable" / "wait" / "w0.svg", kFrameSvg);
  writeFile(dir / "cursors_scalable" / "wait" / "w1.svg", kFrameSvg);
  writeFile(dir / "cursors_scalable" / "wait" / "w2.svg", kFrameSvg);
  writeFile(
      dir / "cursors_scalable" / "wait" / "metadata.json",
      R"json([{"filename": "w0.svg", "hotspot_x": 12, "hotspot_y": 12, "nominal_size": 24, "delay": 250},
              {"filename": "w1.svg", "hotspot_x": 12, "hotspot_y": 12, "nominal_size": 24},
              {"filename": "w2.svg", "hotspot_x": 12, "hotspot_y": 12, "nominal_size": 24, "delay": 70}])json"
  );

  umbriel::SvgCursorTheme theme(dir.string());
  CHECK(theme.valid());

  const auto* arrow = theme.image("left_ptr", 24);
  CHECK(arrow != nullptr);
  CHECK_EQ(arrow->frameCount, 1);
  CHECK_EQ(arrow->pixelHeight, 96);
  // hotspot 2/24 normalized -> 8 of 96 texture px scaled back to logical 24.
  CHECK_EQ(arrow->hotspotX, 2);

  const auto* alias = theme.image("default", 24);
  CHECK(alias != nullptr);

  const auto* animated = theme.image("wait", 24);
  CHECK(animated != nullptr);
  CHECK_EQ(animated->frameCount, 3);
  CHECK_EQ(animated->frameDelayMs, 250);
  CHECK_EQ(theme.imageFrame("wait", 24, 1)->frameDelayMs, 100);
  CHECK_EQ(theme.imageFrame("wait", 24, 2)->frameDelayMs, 70);

  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgThemeRejectsInvalidScalableDelays) {
  const auto dir = makeThemeDir("scalable-delays");
  const auto cursor = dir / "cursors_scalable" / "wait";
  writeFile(cursor / "frame.svg", kFrameSvg);
  writeFile(
      cursor / "metadata.json",
      R"json([{"filename":"frame.svg","nominal_size":24,"hotspot_x":0,"hotspot_y":0,"delay":1e40},
              {"filename":"frame.svg","nominal_size":24,"hotspot_x":0,"hotspot_y":0,"delay":-1e40},
              {"filename":"frame.svg","nominal_size":24,"hotspot_x":0,"hotspot_y":0,"delay":4294967296},
              {"filename":"frame.svg","nominal_size":24,"hotspot_x":0,"hotspot_y":0,"delay":"slow"},
              {"filename":"frame.svg","nominal_size":24,"hotspot_x":0,"hotspot_y":0,"delay":250.5},
              {"filename":"frame.svg","nominal_size":24,"hotspot_x":0,"hotspot_y":0,"delay":2147483647}])json"
  );

  umbriel::SvgCursorTheme theme(dir.string());
  const int expected[] = {100, 100, 100, 100, 250, 2147483647};
  for (int frame = 0; frame < 6; ++frame) {
    const auto* image = theme.imageFrame("wait", 24, frame);
    CHECK(image != nullptr);
    if (image != nullptr) {
      CHECK_EQ(image->frameDelayMs, expected[frame]);
    }
  }
  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgThemeScalableNominalSizeAndFrameHotspots) {
  const auto dir = makeThemeDir("scalable-nominal");
  const auto cursor = dir / "cursors_scalable" / "default";
  writeFile(
      cursor / "f0.svg",
      R"svg(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="16" viewBox="0 0 1 1"><rect width="1" height="1"/></svg>)svg"
  );
  writeFile(
      cursor / "f1.svg",
      R"svg(<svg xmlns="http://www.w3.org/2000/svg" width="16" height="24"><rect width="16" height="24"/></svg>)svg"
  );
  writeFile(
      cursor / "metadata.json",
      R"json([{"filename":"f0.svg","nominal_size":24,"hotspot_x":28,"hotspot_y":6,"delay":50},
              {"filename":"f1.svg","nominal_size":16,"hotspot_x":3,"hotspot_y":18,"delay":70}])json"
  );

  umbriel::SvgCursorTheme theme(dir.string());
  const auto* first = theme.image("default", 24);
  CHECK(first != nullptr);
  if (first != nullptr) {
    CHECK_EQ(first->pixelWidth, 128);
    CHECK_EQ(first->pixelHeight, 64);
    CHECK_EQ(first->hotspotX, 28);
    CHECK_EQ(first->hotspotY, 6);
  }
  const auto* second = theme.imageFrame("default", 24, 1);
  CHECK(second != nullptr);
  if (second != nullptr) {
    CHECK_EQ(second->pixelWidth, 96);
    CHECK_EQ(second->pixelHeight, 144);
    CHECK_EQ(second->hotspotX, 4);
    CHECK_EQ(second->hotspotY, 27);
  }
  const auto xwayland = theme.xwaylandImage("default", 24);
  CHECK(xwayland.has_value());
  if (xwayland) {
    CHECK_EQ(xwayland->pixelWidth, 32);
    CHECK_EQ(xwayland->pixelHeight, 16);
    CHECK_EQ(xwayland->hotspotX, 28);
    CHECK_EQ(xwayland->hotspotY, 6);
  }
  const auto* scaled = theme.image("default", 48);
  CHECK(scaled != nullptr);
  if (scaled != nullptr) {
    CHECK_EQ(scaled->pixelWidth, 256);
    CHECK_EQ(scaled->pixelHeight, 128);
    CHECK_EQ(scaled->hotspotX, 56);
    CHECK_EQ(scaled->hotspotY, 12);
  }
  const auto scaledXwayland = theme.xwaylandImage("default", 48);
  CHECK(scaledXwayland.has_value());
  if (scaledXwayland) {
    CHECK_EQ(scaledXwayland->pixelWidth, 64);
    CHECK_EQ(scaledXwayland->pixelHeight, 32);
    CHECK_EQ(scaledXwayland->hotspotX, 56);
    CHECK_EQ(scaledXwayland->hotspotY, 12);
  }

  writeFile(dir / "theme.toml", "[cursor.default]\nhotspot_x = 0.5\nhotspot_y = 0.5\n");
  umbriel::SvgCursorTheme overridden(dir.string());
  const auto* overrideFrame = overridden.imageFrame("default", 24, 1);
  CHECK(overrideFrame != nullptr);
  if (overrideFrame != nullptr) {
    CHECK_EQ(overrideFrame->hotspotX, 12);
    CHECK_EQ(overrideFrame->hotspotY, 18);
  }
  std::filesystem::remove_all(dir);
}

int main() { return RUN_TESTS(); }
