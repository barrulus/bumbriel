#pragma once

#include "input/cursor_svg_process.h"

#include <chrono>
#include <cstddef>
#include <optional>
#include <string_view>
#include <vector>

namespace umbriel {

  // A private, synchronous protocol. SVG work never runs in the compositor;
  // only bounded source bytes and premultiplied Cairo ARGB32 pixels cross it.
  class SvgCursorWorker {
  public:
    static constexpr size_t kMaxSourceBytes = 1024 * 1024;
    static constexpr int kMaxRasterSide = 1024;

    struct Result {
      double width = 0;
      double height = 0;
      std::vector<unsigned char> pixels;
    };

    SvgCursorWorker() = default;
    ~SvgCursorWorker();
    SvgCursorWorker(const SvgCursorWorker&) = delete;
    SvgCursorWorker& operator=(const SvgCursorWorker&) = delete;

    // Zero raster dimensions query the intrinsic size. Failure of the process
    // or transport disables this instance; loading a new theme creates another.
    std::optional<Result> request(
        std::string_view svg, bool scalable, int width = 0, int height = 0,
        std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::time_point::max()
    );
    bool failed() const;

  private:
    friend class SvgCursorTheme;
    explicit SvgCursorWorker(bool local) : m_local(local) {}
    svg_detail::Process m_process;
    bool m_local = false;
    bool m_failed = false;
  };

  // Internal self-exec entry point; stdin is the private worker socket.
  int runSvgCursorWorker();

} // namespace umbriel
