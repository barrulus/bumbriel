#include "check.h"
#include "core/process.h"
#include "input/cursor_svg.h"
#include "input/cursor_svg_async.h"
#include "input/cursor_svg_limits.h"
#include "input/cursor_svg_worker.h"

#include <wayland-server-core.h>

extern "C" {
#include <wlr/types/wlr_buffer.h>
}

#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <set>
#include <stdexcept>
#include <string>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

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

  std::set<int> children() {
    std::ifstream in("/proc/self/task/" + std::to_string(getpid()) + "/children");
    std::set<int> result;
    int pid = 0;
    while (in >> pid) {
      result.insert(pid);
    }
    return result;
  }

  int newChild(const std::set<int>& before) {
    const auto after = children();
    std::vector<int> added;
    for (const int pid : after) {
      if (!before.contains(pid)) {
        added.push_back(pid);
      }
    }
    CHECK_EQ(added.size(), 1U);
    return added.size() == 1 ? added.front() : -1;
  }

  size_t threads() {
    size_t count = 0;
    for ([[maybe_unused]] const auto& entry : std::filesystem::directory_iterator("/proc/self/task")) {
      ++count;
    }
    return count;
  }

} // namespace

// Keep this first: a direct librsvg render would otherwise leave its pool alive
// before the baseline count, masking the regression in subsequent cases.
UMBRIEL_TEST(cursorSvgFilteredRenderingKeepsThreadsOutOfCompositor) {
  const auto dir = makeThemeDir("worker-isolation");
  writeFile(dir / "theme.toml", "[theme]\nhotspot_x = 0\nhotspot_y = 0\n");
  writeFile(dir / "left_ptr.svg", R"svg(
    <svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">
      <defs><filter id="blur"><feGaussianBlur stdDeviation="2"/></filter></defs>
      <rect x="6" y="6" width="12" height="12" fill="red" filter="url(#blur)"/>
    </svg>)svg");
  const auto beforeChildren = children();
  const auto beforeThreads = threads();
  // Deliberately omit CLOEXEC: the worker must close compositor descriptors,
  // rather than relying only on each caller remembering that flag.
  const auto sentinel = dir / "parent-only";
  const int descriptor = open(sentinel.c_str(), O_CREAT | O_RDWR, 0600);
  CHECK(descriptor >= 0);
  int child = -1;
  {
    umbriel::SvgCursorTheme theme(dir.string());
    auto image = theme.image("left_ptr", 24);
    CHECK(image != std::nullopt);
    if (image != std::nullopt) {
      CHECK(alphaAt(image->buffer.get(), 48, 48) > 200);
      CHECK(alphaAt(image->buffer.get(), 20, 48) > 0);
    }
    child = newChild(beforeChildren);
    if (child > 0) {
      size_t childThreads = 0;
      for ([[maybe_unused]] const auto& task :
           std::filesystem::directory_iterator("/proc/" + std::to_string(child) + "/task")) {
        ++childThreads;
      }
      CHECK(childThreads <= 3); // main thread plus at most two Rayon workers
#ifndef UMBRIEL_ADDRESS_SANITIZED
      rlimit limit{};
      CHECK_EQ(prlimit(child, RLIMIT_AS, nullptr, &limit), 0);
      CHECK(limit.rlim_cur <= 1024ULL * 1024 * 1024);
      CHECK(limit.rlim_max <= 1024ULL * 1024 * 1024);
#endif
      for (const auto& fd : std::filesystem::directory_iterator("/proc/" + std::to_string(child) + "/fd")) {
        std::error_code error;
        CHECK(std::filesystem::read_symlink(fd.path(), error) != sentinel);
      }
    }
    CHECK_EQ(threads(), beforeThreads);
    // Exercise the same spawn helper used elsewhere with a global reaper active.
    CHECK(umbriel::runShellCommand("true"));
  }
  if (child > 0) {
    CHECK(!children().contains(child));
  }
  CHECK_EQ(threads(), beforeThreads);
  if (descriptor >= 0) {
    close(descriptor);
  }
  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgWorkerTimeoutIsBoundedAndDoesNotRetryUntilReload) {
  const auto before = children();
  umbriel::SvgCursorWorker worker;
  CHECK(worker.request(kFrameSvg, false).has_value());
  const int child = newChild(before);
  if (child <= 0) {
    return;
  }
  CHECK_EQ(kill(child, SIGSTOP), 0);
  int status = 0;
  CHECK_EQ(waitpid(child, &status, WUNTRACED), child);
  CHECK(WIFSTOPPED(status));
  const auto started = std::chrono::steady_clock::now();
  CHECK(!worker.request(kFrameSvg, false, 96, 96));
  const auto elapsed = std::chrono::steady_clock::now() - started;
  CHECK(elapsed >= std::chrono::seconds(1));
  CHECK(elapsed < std::chrono::seconds(4));
  CHECK(!children().contains(child));
  const auto retry = std::chrono::steady_clock::now();
  CHECK(!worker.request(kFrameSvg, false, 96, 96));
  CHECK(std::chrono::steady_clock::now() - retry < std::chrono::milliseconds(500));
  umbriel::SvgCursorWorker replacement;
  CHECK(replacement.request(kFrameSvg, false, 96, 96).has_value());
}

UMBRIEL_TEST(cursorSvgWorkerCrashPreservesCachedPixelsAndReloadRecovers) {
  const auto dir = makeThemeDir("worker-crash");
  writeFile(dir / "theme.toml", "[theme]\nhotspot_x = 0\nhotspot_y = 0\n");
  writeFile(dir / "left_ptr.svg", kFrameSvg);
  const auto before = children();
  umbriel::SvgCursorTheme theme(dir.string());
  auto cached = theme.image("left_ptr", 24);
  CHECK(cached != std::nullopt);
  const int child = newChild(before);
  if (child > 0 && cached != std::nullopt) {
    CHECK_EQ(kill(child, SIGKILL), 0);
    CHECK(!theme.image("left_ptr", 30));
    const auto afterCrash = theme.image("left_ptr", 24);
    CHECK(afterCrash.has_value());
    if (afterCrash) {
      CHECK_EQ(afterCrash->buffer, cached->buffer);
    }
    CHECK_EQ(pixelAt(cached->buffer.get(), 48, 48), 0xff000000U);
    umbriel::SvgCursorTheme reloaded(dir.string());
    CHECK(reloaded.image("left_ptr", 30) != std::nullopt);
  }
  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgWorkerRejectsBadRequestsAndContinuesAfterInvalidSvg) {
  umbriel::SvgCursorWorker worker;
  CHECK(!worker.request("not an SVG", false));
  CHECK(!worker.request(std::string(umbriel::SvgCursorWorker::kMaxSourceBytes + 1, 'x'), false));
  CHECK(!worker.request(kFrameSvg, false, -1, 24));
  CHECK(!worker.request(kFrameSvg, false, 0, 24));
  CHECK(!worker.request(kFrameSvg, false, 1025, 24));
  CHECK(!worker.request(kFrameSvg, false, 24, 1025));
  const auto image = worker.request(kFrameSvg, false, 1024, 2);
  CHECK(image.has_value());
  if (image) {
    CHECK_EQ(image->pixels.size(), 1024U * 2 * 4);
  }
  const auto dir = makeThemeDir("worker-source-limit");
  writeFile(dir / "left_ptr.svg", std::string(umbriel::SvgCursorWorker::kMaxSourceBytes + 1, 'x'));
  writeFile(dir / "theme.toml", "[theme]\nhotspot_x = 0\nhotspot_y = 0\n");
  umbriel::SvgCursorTheme theme(dir.string());
  CHECK(theme.image("left_ptr", 24) == std::nullopt);
  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgCacheEvictsByBytesAndKeepsOwnedImagesAlive) {
  const auto dir = makeThemeDir("cache-bytes");
  writeFile(dir / "theme.toml", "[theme]\nhotspot_x = 0.5\nhotspot_y = 0.5\n");
  writeFile(dir / "default.svg", kFrameSvg);
  std::optional<umbriel::SvgCursorTheme::Image> retained;
  {
    const auto before = children();
    umbriel::SvgCursorTheme theme(dir.string());
    retained = theme.xwaylandImage("default", 1024);
    CHECK(retained.has_value());
    // Five distinct rasters of nearly 4 MiB exceed the 16 MiB byte budget,
    // well before the independent entry-count limit is reached.
    for (int size = 1023; size >= 1020; --size) {
      CHECK(theme.xwaylandImage("default", size).has_value());
    }
    const int child = newChild(before);
    if (child > 0) {
      CHECK_EQ(kill(child, SIGKILL), 0);
      CHECK(!theme.xwaylandImage("default", 1024));
      CHECK(theme.xwaylandImage("default", 1020).has_value());
    }
  }
  // Both cache eviction and theme destruction leave a retained image valid.
  if (retained) {
    CHECK_EQ(pixelAt(retained->buffer.get(), 512, 512), 0xff000000U);
    CHECK_EQ(retained->hotspotX, 512);
  }
  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgCacheEvictsLeastRecentlyUsedEntriesAndSharesAliases) {
  const auto dir = makeThemeDir("cache-entries");
  writeFile(dir / "theme.toml", "[theme]\nhotspot_x = 0\nhotspot_y = 0\n");
  // Distinct physical sources stay distinct; symlinks share parsed data and
  // raster storage. Small rasters hit the entry budget without the byte cap.
  for (size_t i = 0; i <= umbriel::SvgCursorLimits::cacheEntries; ++i) {
    writeFile(dir / ("c" + std::to_string(i) + ".svg"), kFrameSvg);
  }
  std::filesystem::create_symlink("c0.svg", dir / "alias.svg");
  const auto before = children();
  umbriel::SvgCursorTheme theme(dir.string());
  auto first = theme.image("c0", 1);
  auto alias = theme.image("alias", 1);
  CHECK(first.has_value() && alias.has_value());
  if (first && alias) {
    CHECK_EQ(first->buffer, alias->buffer);
  }
  for (size_t i = 1; i < umbriel::SvgCursorLimits::cacheEntries; ++i) {
    CHECK(theme.image("c" + std::to_string(i), 1).has_value());
  }
  CHECK(theme.image("alias", 1).has_value()); // touch c0; c1 must become oldest
  CHECK(theme.image("c" + std::to_string(umbriel::SvgCursorLimits::cacheEntries), 1).has_value());
  const int child = newChild(before);
  if (child > 0) {
    CHECK_EQ(kill(child, SIGKILL), 0);
    CHECK(!theme.image("c1", 1));
    CHECK(theme.image("c0", 1).has_value());
    CHECK(theme.image("c2", 1).has_value());
  }
  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgImageMetadataDoesNotChangeWhenCappedRasterIsReused) {
  const auto dir = makeThemeDir("image-value");
  writeFile(dir / "theme.toml", "[theme]\nhotspot_x = 0.5\nhotspot_y = 0.5\n");
  writeFile(dir / "default.svg", kFrameSvg);
  umbriel::SvgCursorTheme theme(dir.string());
  const auto small = theme.image("default", 128);
  const auto large = theme.image("default", 256);
  CHECK(small.has_value() && large.has_value());
  if (small && large) {
    CHECK_EQ(small->buffer, large->buffer);
    CHECK_EQ(small->hotspotX, 64);
    CHECK_EQ(small->scale, 2.0F);
    CHECK_EQ(large->hotspotX, 128);
    CHECK_EQ(large->scale, 1.0F);
  }
  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgRejectsOversizedAndDeepMetadataWithoutKeepingPartialTheme) {
  const auto dir = makeThemeDir("metadata-budget");
  writeFile(dir / "default.svg", kFrameSvg);
  writeFile(dir / "theme.toml", std::string(umbriel::SvgCursorLimits::metadataBytes + 1, ' '));
  {
    umbriel::SvgCursorTheme theme(dir.string());
    CHECK(!theme.valid());
    CHECK(theme.failed());
    CHECK(!theme.image("default", 24));
  }
  writeFile(dir / "theme.toml", "[theme]\nhotspot_x = 0\nhotspot_y = 0\n");
  std::filesystem::create_directories(dir / "cursors_scalable/default");
  writeFile(dir / "cursors_scalable/default/metadata.json", std::string(100, '[') + "0" + std::string(100, ']'));
  {
    umbriel::SvgCursorTheme theme(dir.string());
    CHECK(!theme.valid());
    CHECK(!theme.image("default", 24));
  }
  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgRejectsExcessiveFramesButSharesRepeatedSources) {
  const auto dir = makeThemeDir("frame-budget");
  writeFile(dir / "frames/frame.svg", kFrameSvg);
  const auto metadata = [&](size_t frames, size_t names) {
    std::string text = "[theme]\nhotspot_x = 0\nhotspot_y = 0\n";
    for (size_t name = 0; name < names; ++name) {
      text += "[cursor.c" + std::to_string(name) + "]\nframes = [";
      for (size_t i = 0; i < frames; ++i) {
        text += "\"frames/frame.svg\",";
      }
      text += "]\n";
    }
    writeFile(dir / "theme.toml", text);
  };
  metadata(umbriel::SvgCursorLimits::framesPerCursor, 1);
  {
    umbriel::SvgCursorTheme theme(dir.string());
    CHECK(theme.valid());
    const auto first = theme.image("c0", 24);
    const auto last = theme.imageFrame("c0", 24, 255);
    CHECK(first.has_value() && last.has_value());
    if (first && last) {
      CHECK_EQ(first->buffer, last->buffer);
      CHECK_EQ(last->frameCount, 256);
    }
  }
  metadata(umbriel::SvgCursorLimits::framesPerCursor + 1, 1);
  {
    umbriel::SvgCursorTheme theme(dir.string());
    CHECK(!theme.valid());
  }
  // 17 * 256 references exceed the aggregate frame budget. Source sharing
  // prevents repeated file reads from hiding which limit this exercises.
  metadata(256, 17);
  {
    umbriel::SvgCursorTheme theme(dir.string());
    CHECK(!theme.valid());
    CHECK(!theme.image("c0", 24));
  }
  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgRejectsAggregateSourceAndNameBudgets) {
  const auto dir = makeThemeDir("source-budget");
  writeFile(dir / "theme.toml", "[theme]\nhotspot_x = 0\nhotspot_y = 0\n");
  std::string padded(kFrameSvg);
  padded.resize(umbriel::SvgCursorWorker::kMaxSourceBytes, ' ');
  for (int i = 0; i < 17; ++i) {
    writeFile(dir / ("c" + std::to_string(i) + ".svg"), padded);
  }
  {
    umbriel::SvgCursorTheme theme(dir.string());
    CHECK(!theme.valid());
    CHECK(!theme.image("c0", 24));
  }
  std::filesystem::remove_all(dir);
  writeFile(dir / "default.svg", kFrameSvg);
  for (size_t i = 0; i < umbriel::SvgCursorLimits::cursorNames; ++i) {
    std::filesystem::create_symlink("default.svg", dir / ("c" + std::to_string(i) + ".svg"));
  }
  {
    umbriel::SvgCursorTheme theme(dir.string());
    CHECK(!theme.valid());
    CHECK(!theme.image("default", 24));
  }
  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgRejectsAggregateMetadataAndDirectoryBudgets) {
  const auto dir = makeThemeDir("metadata-and-directory-budget");
  writeFile(dir / "cursors_scalable/default/frame.svg", kFrameSvg);
  std::string metadata = R"([{"filename":"frame.svg","nominal_size":24,"hotspot_x":0,"hotspot_y":0}])";
  metadata.resize(umbriel::SvgCursorLimits::metadataBytes, ' ');
  writeFile(dir / "cursors_scalable/default/metadata.json", metadata);
  // Aliases share source bytes, but metadata parsing still consumes work.
  for (int i = 0; i < 16; ++i) {
    std::filesystem::create_directory_symlink("default", dir / "cursors_scalable" / ("c" + std::to_string(i)));
  }
  {
    umbriel::SvgCursorTheme theme(dir.string());
    CHECK(!theme.valid());
    CHECK(theme.failed());
    CHECK(!theme.image("default", 24));
  }
  std::filesystem::remove_all(dir);
  for (size_t i = 0; i <= umbriel::SvgCursorLimits::directoryEntries; ++i) {
    writeFile(dir / ("unrelated-" + std::to_string(i)), "");
  }
  {
    umbriel::SvgCursorTheme theme(dir.string());
    CHECK(!theme.valid());
    CHECK(theme.failed());
  }
  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgWorkerHonoursCallerDeadline) {
  const auto before = children();
  umbriel::SvgCursorWorker worker;
  CHECK(worker.request(kFrameSvg, false).has_value());
  const int child = newChild(before);
  if (child <= 0) {
    return;
  }
  CHECK_EQ(kill(child, SIGSTOP), 0);
  int status = 0;
  CHECK_EQ(waitpid(child, &status, WUNTRACED), child);
  const auto started = std::chrono::steady_clock::now();
  CHECK(!worker.request(kFrameSvg, false, 96, 96, started + std::chrono::milliseconds(50)));
  CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(1));
}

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
  auto image = theme.image("left_ptr", 24);
  CHECK(image != std::nullopt);
  if (image != std::nullopt) {
    CHECK_NEAR(alphaAt(image->buffer.get(), 5 * 4, 5 * 4), 128, 1);
    CHECK_NEAR(alphaAt(image->buffer.get(), 14 * 4, 5 * 4), 128, 1);
    CHECK_EQ(alphaAt(image->buffer.get(), 11 * 4, 5 * 4), 0);
    CHECK_EQ(alphaAt(image->buffer.get(), 5 * 4, 15 * 4), 0);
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
  auto image = theme.image("left_ptr", 24);
  CHECK(image != std::nullopt);
  if (image != std::nullopt) {
    CHECK_EQ(alphaAt(image->buffer.get(), 4 * 4, 4 * 4), 255);
    CHECK_EQ(alphaAt(image->buffer.get(), 7 * 4, 7 * 4), 0);
    CHECK_EQ(alphaAt(image->buffer.get(), 14 * 4, 7 * 4), 255);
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
  auto image = theme.image("left_ptr", 24);
  CHECK(image != std::nullopt);
  if (image != std::nullopt) {
    CHECK_NEAR(alphaAt(image->buffer.get(), 3 * 4, 4 * 4), 128, 1);
    CHECK_NEAR(alphaAt(image->buffer.get(), 8 * 4, 4 * 4), 128, 1);
    CHECK_EQ(pixelAt(image->buffer.get(), 8 * 4, 4 * 4) & 0x00ffffffU, 0x00000080U);
    CHECK_NEAR(alphaAt(image->buffer.get(), 4 * 4, 17 * 4), 64, 1);
    CHECK_NEAR(alphaAt(image->buffer.get(), 18 * 4, 4 * 4), 128, 1);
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
  auto image = theme.image("left_ptr", 24);
  CHECK(image != std::nullopt);
  if (image != std::nullopt) {
    const uint32_t left = pixelAt(image->buffer.get(), 2 * 4, 12 * 4);
    const uint32_t right = pixelAt(image->buffer.get(), 21 * 4, 12 * 4);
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
  auto image = theme.image("left_ptr", 24);
  CHECK(image != std::nullopt);
  if (image != std::nullopt) {
    const int outside = alphaAt(image->buffer.get(), 6 * 4, 12 * 4);
    const int center = alphaAt(image->buffer.get(), 12 * 4, 12 * 4);
    CHECK(outside > 0);
    CHECK(outside < center);
    CHECK(center < 255);
    CHECK_EQ(alphaAt(image->buffer.get(), 0, 0), 0);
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
  CHECK(theme.image("broken", 24) == std::nullopt);
  CHECK(theme.image("dimensionless", 24) == std::nullopt);
  auto image = theme.image("sized", 24);
  CHECK(image != std::nullopt);
  if (image != std::nullopt) {
    CHECK_EQ(image->pixelWidth, 192);
    CHECK_EQ(image->pixelHeight, 96);
    CHECK_EQ(alphaAt(image->buffer.get(), 96, 48), 255);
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
  auto arc = theme.image("arc", 24);
  auto reference = theme.image("reference", 24);
  CHECK(arc != std::nullopt);
  CHECK(reference != std::nullopt);
  if (arc != std::nullopt && reference != std::nullopt) {
    for (int y = 0; y < 96; ++y) {
      for (int x = 0; x < 96; ++x) {
        CHECK_EQ(pixelAt(arc->buffer.get(), x, y), pixelAt(reference->buffer.get(), x, y));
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
  auto image = theme.image("left_ptr", 24);
  CHECK(image != std::nullopt);
  CHECK_EQ(image->frameCount, 1);
  CHECK_EQ(image->frameDelayMs, 0);
  CHECK_EQ(image->pixelHeight, 96); // 24 logical * 4x supersample
  CHECK(theme.image("missing", 24) == std::nullopt);

  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgThemeRejectsNonFiniteHotspots) {
  const auto dir = makeThemeDir("nonfinite-hotspots");
  writeFile(dir / "left_ptr.svg", kFrameSvg);

  writeFile(dir / "theme.toml", "[theme]\nhotspot_x = nan\nhotspot_y = 0.0\n");
  umbriel::SvgCursorTheme invalidX(dir.string());
  CHECK(invalidX.image("left_ptr", 24) == std::nullopt);
  CHECK(!invalidX.xwaylandImage("left_ptr", 24));

  writeFile(dir / "theme.toml", "[theme]\nhotspot_x = 0.0\nhotspot_y = nan\n");
  umbriel::SvgCursorTheme invalidY(dir.string());
  CHECK(invalidY.image("left_ptr", 24) == std::nullopt);
  CHECK(!invalidY.xwaylandImage("left_ptr", 24));

  writeFile(
      dir / "theme.toml",
      "[theme]\nhotspot_x = 0.25\nhotspot_y = 0.5\n"
      "[cursor.left_ptr]\nhotspot_x = nan\nhotspot_y = 0.0\n"
  );
  umbriel::SvgCursorTheme invalidOverride(dir.string());
  auto image = invalidOverride.image("left_ptr", 24);
  CHECK(image != std::nullopt);
  if (image != std::nullopt) {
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
  auto small = theme.image("small", 24);
  CHECK(small != std::nullopt);
  if (small != std::nullopt) {
    CHECK_EQ(small->pixelWidth, 96);
    CHECK_EQ(small->pixelHeight, 96);
    CHECK_EQ(small->hotspotX, 12);
  }
  auto larger = theme.image("small", 48);
  CHECK(larger != std::nullopt);
  if (larger != std::nullopt) {
    CHECK_EQ(larger->pixelHeight, 192);
    CHECK_EQ(larger->hotspotX, 24);
  }
  auto capped = theme.image("small", 512);
  CHECK(capped != std::nullopt);
  if (capped != std::nullopt) {
    CHECK_EQ(capped->pixelHeight, 256);
    CHECK_EQ(capped->hotspotX, 256);
  }
  auto wide = theme.image("wide", 48);
  CHECK(wide != std::nullopt);
  if (wide != std::nullopt) {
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
  auto image = scalable.image("left_ptr", 65);
  CHECK(image != std::nullopt);
  if (image != std::nullopt) {
    CHECK_EQ(image->hotspotX, 64);
    CHECK_EQ(image->hotspotY, 64);
  }
  std::filesystem::remove_all(dir / "cursors_scalable");
  umbriel::SvgCursorTheme flat(dir.string());
  image = flat.image("arrow", 65);
  CHECK(image != std::nullopt);
  if (image != std::nullopt) {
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

  auto first = theme.image("spin", 24);
  CHECK(first != std::nullopt);
  CHECK_EQ(first->frameCount, 2);
  CHECK_EQ(first->frame, 0);
  CHECK_EQ(first->frameDelayMs, 50);

  auto second = theme.imageFrame("spin", 24, 1);
  CHECK(second != std::nullopt);
  CHECK_EQ(second->frame, 1);
  CHECK_EQ(second->frameDelayMs, 150);
  CHECK(second->buffer != first->buffer); // distinct frame renders

  // Out-of-range frames clamp; hotspot is shared across frames.
  auto clamped = theme.imageFrame("spin", 24, 99);
  CHECK(clamped != std::nullopt);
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
  CHECK(theme.image("evil", 24) == std::nullopt);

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
  auto image = theme.image("spin", 24);
  CHECK(image != std::nullopt);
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

  auto arrow = theme.image("left_ptr", 24);
  CHECK(arrow != std::nullopt);
  CHECK_EQ(arrow->frameCount, 1);
  CHECK_EQ(arrow->pixelHeight, 96);
  // hotspot 2/24 normalized -> 8 of 96 texture px scaled back to logical 24.
  CHECK_EQ(arrow->hotspotX, 2);

  auto alias = theme.image("default", 24);
  CHECK(alias != std::nullopt);

  auto animated = theme.image("wait", 24);
  CHECK(animated != std::nullopt);
  CHECK_EQ(animated->frameCount, 3);
  CHECK_EQ(animated->frameDelayMs, 250);
  const auto second = theme.imageFrame("wait", 24, 1);
  const auto third = theme.imageFrame("wait", 24, 2);
  CHECK(second.has_value() && third.has_value());
  if (second && third) {
    CHECK_EQ(second->frameDelayMs, 100);
    CHECK_EQ(third->frameDelayMs, 70);
  }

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
    auto image = theme.imageFrame("wait", 24, frame);
    CHECK(image != std::nullopt);
    if (image != std::nullopt) {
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
  auto first = theme.image("default", 24);
  CHECK(first != std::nullopt);
  if (first != std::nullopt) {
    CHECK_EQ(first->pixelWidth, 128);
    CHECK_EQ(first->pixelHeight, 64);
    CHECK_EQ(first->hotspotX, 28);
    CHECK_EQ(first->hotspotY, 6);
  }
  auto second = theme.imageFrame("default", 24, 1);
  CHECK(second != std::nullopt);
  if (second != std::nullopt) {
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
  auto scaled = theme.image("default", 48);
  CHECK(scaled != std::nullopt);
  if (scaled != std::nullopt) {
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
  auto overrideFrame = overridden.imageFrame("default", 24, 1);
  CHECK(overrideFrame != std::nullopt);
  if (overrideFrame != std::nullopt) {
    CHECK_EQ(overrideFrame->hotspotX, 12);
    CHECK_EQ(overrideFrame->hotspotY, 18);
  }
  std::filesystem::remove_all(dir);
}

namespace {
  auto eventLoop() {
    return std::unique_ptr<wl_event_loop, decltype(&wl_event_loop_destroy)>(
        wl_event_loop_create(), wl_event_loop_destroy
    );
  }
  bool pumpUntil(wl_event_loop* loop, const std::function<bool()>& done) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
    while (!done() && std::chrono::steady_clock::now() < deadline) {
      CHECK_EQ(wl_event_loop_dispatch(loop, 20), 0);
    }
    const bool complete = done();
    CHECK(complete);
    return complete;
  }
} // namespace

UMBRIEL_TEST(cursorSvgAsyncReturnsPendingAndSharesAliasPixels) {
  const auto dir = makeThemeDir("async-pixels");
  writeFile(dir / "theme.toml", "[theme]\nhotspot_x = 0.25\nhotspot_y = 0.5\n");
  writeFile(dir / "default.svg", kFrameSvg);
  std::filesystem::create_symlink("default.svg", dir / "alias.svg");
  auto loop = eventLoop();
  const auto baseline = threads();
  int notifications = 0;
  umbriel::SvgCursorAsync theme(loop.get(), dir.string(), [&](bool) { ++notifications; });
  CHECK(!theme.image("default", 24));
  CHECK(theme.pending());
  CHECK_EQ(notifications, 0);
  CHECK(pumpUntil(loop.get(), [&] { return theme.image("default", 24).has_value(); }));
  const auto first = theme.image("default", 24);
  CHECK(pumpUntil(loop.get(), [&] { return theme.image("alias", 24).has_value(); }));
  const auto alias = theme.image("alias", 24);
  CHECK(first && alias);
  if (first && alias) {
    CHECK_EQ(first->buffer, alias->buffer);
    CHECK_EQ(pixelAt(first->buffer.get(), 48, 48), 0xff000000U);
    CHECK_EQ(first->hotspotX, 6);
    CHECK_EQ(first->hotspotY, 12);
  }
  CHECK(pumpUntil(loop.get(), [&] { return theme.xwaylandImage("default", 24).has_value(); }));
  const auto raw = theme.xwaylandImage("default", 24);
  if (raw) {
    CHECK_EQ(raw->pixelWidth, 24);
    CHECK_EQ(raw->scale, 1.0F);
  }
  CHECK_EQ(threads(), baseline);
  const int beforeMissing = notifications;
  CHECK(!theme.image("missing", 24));
  CHECK(pumpUntil(loop.get(), [&] { return !theme.pending(); }));
  CHECK_EQ(notifications, beforeMissing + 1);
  for (int i = 0; i < 10; ++i) {
    CHECK(!theme.image("missing", 24));
    CHECK(!theme.pending());
  }
  CHECK_EQ(notifications, beforeMissing + 1);
  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgAsyncCoalescesDemandAndKeepsTheEventLoopResponsive) {
  const auto dir = makeThemeDir("async-demand");
  writeFile(dir / "theme.toml", "[theme]\nhotspot_x = 0\nhotspot_y = 0\n");
  writeFile(dir / "default.svg", kFrameSvg);
  auto loop = eventLoop();
  const auto before = children();
  int normal = 0, raw = 0;
  umbriel::SvgCursorAsync theme(loop.get(), dir.string(), [&](bool xwayland) {
    if (xwayland) {
      ++raw;
    } else {
      ++normal;
    }
  });
  CHECK(pumpUntil(loop.get(), [&] { return theme.image("default", 24).has_value(); }));
  const int child = newChild(before);
  if (child <= 0) {
    return;
  }
  CHECK_EQ(kill(child, SIGSTOP), 0);
  int status = 0;
  CHECK_EQ(waitpid(child, &status, WUNTRACED), child);
  const int previous = normal;
  const auto start = std::chrono::steady_clock::now();
  CHECK(!theme.image("default", 30)); // already in flight; may populate cache
  for (int size = 31; size <= 1000; ++size) {
    CHECK(!theme.image("default", size));
  }
  CHECK(!theme.image("default", 32)); // latest normal demand replaces all queued sizes
  CHECK(!theme.xwaylandImage("default", 25));
  bool timerRan = false;
  auto* timer = wl_event_loop_add_timer(
      loop.get(),
      [](void* data) {
        *static_cast<bool*>(data) = true;
        return 0;
      },
      &timerRan
  );
  wl_event_source_timer_update(timer, 1);
  CHECK(pumpUntil(loop.get(), [&] { return timerRan; }));
  CHECK(std::chrono::steady_clock::now() - start < std::chrono::milliseconds(250));
  wl_event_source_remove(timer);
  CHECK_EQ(kill(child, SIGCONT), 0);
  CHECK(pumpUntil(loop.get(), [&] { return !theme.pending() && !theme.pending(true); }));
  CHECK_EQ(normal, previous + 1); // old in-flight completion cannot notify its old owner
  CHECK_EQ(raw, 1);
  CHECK(theme.image("default", 32).has_value());
  CHECK(theme.image("default", 30).has_value());
  CHECK(theme.xwaylandImage("default", 25).has_value());
  CHECK_EQ(kill(child, SIGKILL), 0);
  CHECK(!theme.image("default", 31)); // never rendered: the queue was coalesced
  CHECK(pumpUntil(loop.get(), [&] { return theme.failed(); }));
  CHECK(theme.image("default", 24).has_value());
  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgAsyncTimeoutKeepsCachedPixelsAndCancellationDropsCallbacks) {
  const auto dir = makeThemeDir("async-timeout");
  writeFile(dir / "theme.toml", "[theme]\nhotspot_x = 0\nhotspot_y = 0\n");
  writeFile(dir / "default.svg", kFrameSvg);
  auto loop = eventLoop();
  const auto before = children();
  int normal = 0, raw = 0;
  umbriel::SvgCursorAsync theme(loop.get(), dir.string(), [&](bool xwayland) {
    if (xwayland) {
      ++raw;
    } else {
      ++normal;
    }
  });
  CHECK(pumpUntil(loop.get(), [&] { return theme.image("default", 24).has_value(); }));
  const int previous = normal;
  CHECK(!theme.image("default", 30));
  theme.cancel();
  CHECK(!theme.xwaylandImage("default", 25));
  CHECK(pumpUntil(loop.get(), [&] { return raw > 0; }));
  CHECK_EQ(normal, previous);
  const int child = newChild(before);
  if (child <= 0) {
    return;
  }
  CHECK_EQ(kill(child, SIGSTOP), 0);
  int status = 0;
  CHECK_EQ(waitpid(child, &status, WUNTRACED), child);
  CHECK(!theme.image("default", 31));
  CHECK(pumpUntil(loop.get(), [&] { return theme.failed(); }));
  const auto cached = theme.image("default", 24);
  CHECK(cached.has_value());
  if (cached) {
    CHECK_EQ(pixelAt(cached->buffer.get(), 48, 48), 0xff000000U);
  }
  CHECK(!theme.pending());
  CHECK(!theme.image("default", 32));
  CHECK(!theme.pending());
  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgAsyncReplacementDiscardsStaleResultsWithoutWaiting) {
  const auto dir = makeThemeDir("async-replace");
  writeFile(dir / "theme.toml", "[theme]\nhotspot_x = 0\nhotspot_y = 0\n");
  writeFile(dir / "default.svg", kFrameSvg);
  auto loop = eventLoop();
  const auto before = children();
  int oldNotifications = 0;
  auto old = std::make_unique<umbriel::SvgCursorAsync>(loop.get(), dir.string(), [&](bool) { ++oldNotifications; });
  CHECK(pumpUntil(loop.get(), [&] { return old->image("default", 24).has_value(); }));
  const auto retained = old->image("default", 24);
  const int child = newChild(before);
  if (child <= 0) {
    return;
  }
  CHECK_EQ(kill(child, SIGSTOP), 0);
  int status = 0;
  CHECK_EQ(waitpid(child, &status, WUNTRACED), child);
  CHECK(!old->image("default", 30));
  CHECK_EQ(wl_event_loop_dispatch(loop.get(), 0), 0);
  const int previous = oldNotifications;
  const auto start = std::chrono::steady_clock::now();
  old.reset();
  CHECK(std::chrono::steady_clock::now() - start < std::chrono::milliseconds(100));
  writeFile(
      dir / "default.svg",
      R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24"><rect width="24" height="24" fill="blue"/></svg>)"
  );
  umbriel::SvgCursorAsync replacement(loop.get(), dir.string(), [](bool) {});
  CHECK(pumpUntil(loop.get(), [&] { return replacement.image("default", 24).has_value(); }));
  const auto current = replacement.image("default", 24);
  CHECK(current && retained);
  if (current && retained) {
    CHECK_EQ(pixelAt(current->buffer.get(), 48, 48), 0xff0000ffU);
    CHECK_EQ(pixelAt(retained->buffer.get(), 48, 48), 0xff000000U);
  }
  CHECK_EQ(oldNotifications, previous);
  std::filesystem::remove_all(dir);
}

UMBRIEL_TEST(cursorSvgAsyncEvictsLargeRastersAndRetainsConsumerImages) {
  const auto dir = makeThemeDir("async-cache");
  writeFile(dir / "theme.toml", "[theme]\nhotspot_x = 0\nhotspot_y = 0\n");
  writeFile(dir / "default.svg", kFrameSvg);
  auto loop = eventLoop();
  const auto before = children();
  umbriel::SvgCursorAsync theme(loop.get(), dir.string(), [](bool) {});
  CHECK(pumpUntil(loop.get(), [&] { return theme.xwaylandImage("default", 1024).has_value(); }));
  const auto retained = theme.xwaylandImage("default", 1024);
  for (int size = 1023; size >= 1020; --size) {
    CHECK(pumpUntil(loop.get(), [&] { return theme.xwaylandImage("default", size).has_value(); }));
  }
  const int child = newChild(before);
  if (child > 0) {
    CHECK_EQ(kill(child, SIGKILL), 0);
  }
  CHECK(!theme.xwaylandImage("default", 1024));
  CHECK(theme.xwaylandImage("default", 1020).has_value());
  if (retained) {
    CHECK_EQ(pixelAt(retained->buffer.get(), 512, 512), 0xff000000U);
  }
  std::filesystem::remove_all(dir);
}

int main(int argc, char** argv) {
  if (argc == 2 && std::strcmp(argv[1], "--cursor-svg-theme-worker") == 0) {
    return umbriel::runSvgCursorThemeWorker();
  }
  if (argc == 2 && std::strcmp(argv[1], "--cursor-svg-worker") == 0) {
    return umbriel::runSvgCursorWorker();
  }
  umbriel::installChildReaper();
  return RUN_TESTS();
}
