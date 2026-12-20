#pragma once

#include "input/cursor_svg.h"

#include <functional>
#include <memory>
#include <string_view>

struct wl_event_loop;

namespace umbriel {
  // Event-loop facade. File IO, parsing and rasterization run in one self-exec
  // helper. Misses return immediately; changed(raw) invites the current owner
  // to query again. Neither completion nor cancellation changes cursor ownership.
  class SvgCursorAsync {
  public:
    SvgCursorAsync(wl_event_loop* loop, std::string_view directory, std::function<void(bool)> changed);
    ~SvgCursorAsync();
    SvgCursorAsync(const SvgCursorAsync&) = delete;
    SvgCursorAsync& operator=(const SvgCursorAsync&) = delete;
    std::optional<SvgCursorTheme::Image> image(std::string_view name, int size);
    std::optional<SvgCursorTheme::Image> imageFrame(std::string_view name, int size, int frame);
    std::optional<SvgCursorTheme::Image> xwaylandImage(std::string_view name, int size);
    bool pending(bool raw = false) const;
    bool failed() const;
    void cancel(bool raw = false);

  private:
    struct State;
    std::unique_ptr<State> m_state;
  };
  int runSvgCursorThemeWorker();
} // namespace umbriel
