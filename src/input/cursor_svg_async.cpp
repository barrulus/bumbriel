#include "input/cursor_svg_async.h"

#include "core/log.h"
#include "input/cursor_svg_limits.h"
#include "input/cursor_svg_process.h"
#include "input/cursor_svg_worker.h"
#include "scene/cairo_buffer.h"

#include <algorithm>
#include <array>
#include <cairo.h>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <map>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>
#include <vector>
#include <wayland-server-core.h>
extern "C" {
#include <wlr/types/wlr_buffer.h>
}

namespace umbriel {
  namespace {
    constexpr Logger kLog("cursor-svg-async");
    constexpr uint32_t kMagic = 0x53564732;
    constexpr int kTimeoutMs = 2000;
    constexpr size_t kDispatchBytes = 64 * 1024;
    enum class Operation : uint32_t { Load, Image, Raw };
    enum class Status : uint32_t { Missing, Image, Loaded, Failed };
    struct Request {
      uint32_t magic = kMagic;
      Operation operation = Operation::Load;
      int32_t size = 0;
      int32_t frame = 0;
      std::array<char, 4096> name{};
    };
    struct Reply {
      uint32_t magic = kMagic;
      Status status = Status::Missing;
      uint64_t cacheId = 0;
      int32_t width = 0, height = 0;
      int32_t hotspotX = 0, hotspotY = 0;
      float scale = 1;
      int32_t frame = 0, frameCount = 1, delay = 0;
    };
    struct Key {
      std::string name;
      int size = 0, frame = 0;
      bool raw = false;
      auto operator<=>(const Key&) const = default;
    };
    struct Cached {
      std::optional<SvgCursorTheme::Image> image;
      size_t bytes = 0;
      uint64_t use = 0;
    };
    bool validImage(const Reply& reply) {
      return reply.cacheId != 0
          && reply.width > 0
          && reply.height > 0
          && reply.width <= SvgCursorWorker::kMaxRasterSide
          && reply.height <= SvgCursorWorker::kMaxRasterSide
          && std::isfinite(reply.scale)
          && reply.scale > 0
          && reply.hotspotX >= 0
          && reply.hotspotY >= 0
          && reply.hotspotX < reply.width / static_cast<double>(reply.scale)
          && reply.hotspotY < reply.height / static_cast<double>(reply.scale)
          && reply.frameCount > 0
          && reply.frameCount <= static_cast<int>(SvgCursorLimits::framesPerCursor)
          && reply.frame >= 0
          && reply.frame < reply.frameCount
          && reply.delay >= 0;
    }
  } // namespace

  struct SvgCursorAsync::State {
    svg_detail::Process process;
    wl_event_source* fd = nullptr;
    wl_event_source* timer = nullptr;
    std::function<void(bool)> changed;
    bool broken = false, handshake = false, loaded = false, busy = true;
    Request request;
    Reply reply;
    size_t sent = 0, received = 0, pixelOffset = 0;
    std::vector<unsigned char> pixels;
    std::optional<Key> active;
    std::array<std::optional<Key>, 2> desired, queued;
    std::map<Key, Cached> cache;
    size_t cacheBytes = 0;
    uint64_t clock = 0;
    size_t nextLane = 0;

    State(wl_event_loop* loop, std::string_view directory, std::function<void(bool)> callback)
        : changed(std::move(callback)) {
      if (directory.empty() || directory.size() >= request.name.size() || directory.contains('\0')) {
        broken = true;
        return;
      }
      std::memcpy(request.name.data(), directory.data(), directory.size());
      if (!process.launch("--cursor-svg-theme-worker")) {
        broken = true;
        return;
      }
      fd = wl_event_loop_add_fd(loop, process.socket(), WL_EVENT_READABLE, onFd, this);
      timer = wl_event_loop_add_timer(loop, onTimeout, this);
      if (fd == nullptr || timer == nullptr) {
        fail(false);
        return;
      }
      wl_event_source_timer_update(timer, kTimeoutMs);
    }
    ~State() { shutdown(); }
    void shutdown() {
      if (fd != nullptr) {
        wl_event_source_remove(fd);
        fd = nullptr;
      }
      if (timer != nullptr) {
        wl_event_source_remove(timer);
        timer = nullptr;
      }
      process.stop();
    }
    void fail(bool notify = true) {
      broken = true;
      busy = false;
      queued = {};
      active.reset();
      pixels.clear();
      shutdown();
      kLog.warn("SVG theme helper failed or timed out; using cached images or Xcursor until reload");
      if (notify) {
        const auto callback = changed;
        callback(false);
        callback(true);
      }
    }
    static int onTimeout(void* data) {
      static_cast<State*>(data)->fail();
      return 0;
    }
    static int onFd(int, uint32_t mask, void* data) {
      auto* self = static_cast<State*>(data);
      if ((mask & (WL_EVENT_HANGUP | WL_EVENT_ERROR)) != 0) {
        self->fail();
        return 0;
      }
      self->dispatch();
      return 0;
    }
    void interest() {
      wl_event_source_fd_update(fd, !handshake || sent == sizeof(request) ? WL_EVENT_READABLE : WL_EVENT_WRITABLE);
    }
    // One dispatch transfers at most 64 KiB. No blocking wait or filesystem calls
    // occur on this side, including startup and cancellation.
    bool chunk(void* bytes, size_t size, size_t& offset, bool sending, size_t& budget) {
      while (offset < size && budget > 0) {
        const size_t count = std::min(size - offset, budget);
        auto* at = static_cast<unsigned char*>(bytes) + offset;
        const ssize_t transferred = sending ? send(process.socket(), at, count, MSG_NOSIGNAL | MSG_DONTWAIT)
                                            : recv(process.socket(), at, count, MSG_DONTWAIT);
        if (transferred < 0 && errno == EINTR) {
          return false;
        }
        if (transferred < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
          return false;
        }
        if (transferred <= 0) {
          fail();
          return false;
        }
        offset += static_cast<size_t>(transferred);
        budget -= static_cast<size_t>(transferred);
      }
      return offset == size;
    }
    void dispatch() {
      if (!handshake) {
        if (!process.receive()) {
          fail();
          return;
        }
        handshake = true;
      }
      size_t budget = kDispatchBytes;
      if (!busy) {
        return;
      }
      if (!chunk(&request, sizeof(request), sent, true, budget)) {
        if (!broken) {
          interest();
        }
        return;
      }
      interest();
      if (received < sizeof(reply)) {
        if (!chunk(&reply, sizeof(reply), received, false, budget)) {
          return;
        }
        if (reply.magic != kMagic || reply.status > Status::Failed) {
          fail();
          return;
        }
        if (reply.status == Status::Failed) {
          fail();
          return;
        }
        if (!loaded) {
          if (reply.status != Status::Loaded) {
            fail();
            return;
          }
          loaded = true;
          finish();
          return;
        }
        if (reply.status == Status::Loaded || (reply.status == Status::Image && !validImage(reply))) {
          fail();
          return;
        }
        if (reply.status == Status::Image) {
          pixels.resize(static_cast<size_t>(reply.width) * reply.height * 4);
        }
      }
      if (!chunk(pixels.data(), pixels.size(), pixelOffset, false, budget)) {
        return;
      }
      finish();
    }
    void beginNext() {
      if (broken || !loaded || busy) {
        return;
      }
      for (size_t n = 0; n < queued.size(); ++n) {
        const size_t lane = (nextLane + n) % queued.size();
        if (!queued[lane]) {
          continue;
        }
        active = std::move(queued[lane]);
        queued[lane].reset();
        nextLane = 1 - lane;
        request = {};
        request.operation = active->raw ? Operation::Raw : Operation::Image;
        request.size = active->size;
        request.frame = active->frame;
        std::memcpy(request.name.data(), active->name.data(), active->name.size());
        busy = true;
        sent = received = pixelOffset = 0;
        reply = {};
        pixels.clear();
        wl_event_source_timer_update(timer, kTimeoutMs);
        interest();
        return;
      }
    }
    void finish() {
      const auto completed = active;
      if (completed) {
        std::optional<SvgCursorTheme::Image> image;
        if (reply.status == Status::Image) {
          image.emplace();
          for (const auto& [key, cached] : cache) {
            if (cached.image && cached.image->cacheId == reply.cacheId) {
              if (cached.image->pixelWidth != reply.width || cached.image->pixelHeight != reply.height) {
                fail();
                return;
              }
              image->buffer = cached.image->buffer;
              break;
            }
          }
          if (!image->buffer) {
            cairo_surface_t* surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, reply.width, reply.height);
            if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
              cairo_surface_destroy(surface);
              fail();
              return;
            }
            std::memcpy(cairo_image_surface_get_data(surface), pixels.data(), pixels.size());
            cairo_surface_mark_dirty(surface);
            image->buffer = std::shared_ptr<wlr_buffer>(createCairoBuffer(surface), wlr_buffer_drop);
          }
          image->cacheId = reply.cacheId;
          image->pixelWidth = reply.width;
          image->pixelHeight = reply.height;
          image->hotspotX = reply.hotspotX;
          image->hotspotY = reply.hotspotY;
          image->scale = reply.scale;
          image->frame = reply.frame;
          image->frameCount = reply.frameCount;
          image->frameDelayMs = reply.delay;
        }
        const size_t bytes = pixels.size();
        while (!cache.empty()
               && (cache.size() >= SvgCursorLimits::cacheEntries || bytes > SvgCursorLimits::cacheBytes - cacheBytes)) {
          const auto oldest =
              std::ranges::min_element(cache, [](const auto& a, const auto& b) { return a.second.use < b.second.use; });
          cacheBytes -= oldest->second.bytes;
          cache.erase(oldest);
        }
        cache.emplace(*completed, Cached{std::move(image), bytes, ++clock});
        cacheBytes += bytes;
      }
      busy = false;
      active.reset();
      pixels.clear();
      wl_event_source_timer_update(timer, 0);
      beginNext();
      if (completed && desired[completed->raw] == completed) {
        const auto callback = changed;
        callback(completed->raw);
      }
    }
    std::optional<SvgCursorTheme::Image> get(std::string_view name, int size, int frame, bool raw) {
      if (name.empty()
          || name.size() > 255
          || name.contains('\0')
          || size <= 0
          || frame < 0
          || frame >= static_cast<int>(SvgCursorLimits::framesPerCursor)) {
        desired[raw].reset();
        queued[raw].reset();
        return std::nullopt;
      }
      Key key{std::string(name), size, frame, raw};
      desired[raw] = key;
      if (auto found = cache.find(key); found != cache.end()) {
        found->second.use = ++clock;
        queued[raw].reset();
        return found->second.image;
      }
      if (!broken) {
        queued[raw] = active == key ? std::nullopt : std::optional<Key>(key);
        beginNext();
      }
      return std::nullopt;
    }
  };

  SvgCursorAsync::SvgCursorAsync(wl_event_loop* loop, std::string_view directory, std::function<void(bool)> changed)
      : m_state(std::make_unique<State>(loop, directory, std::move(changed))) {}
  SvgCursorAsync::~SvgCursorAsync() = default;
  bool SvgCursorAsync::failed() const { return m_state->broken || m_state->process.failed(); }
  bool SvgCursorAsync::pending(bool raw) const {
    return !m_state->broken
        && m_state->desired[raw]
        && (m_state->queued[raw] == m_state->desired[raw] || m_state->active == m_state->desired[raw]);
  }
  void SvgCursorAsync::cancel(bool raw) {
    m_state->desired[raw].reset();
    m_state->queued[raw].reset();
  }
  std::optional<SvgCursorTheme::Image> SvgCursorAsync::image(std::string_view name, int size) {
    return imageFrame(name, size, 0);
  }
  std::optional<SvgCursorTheme::Image> SvgCursorAsync::imageFrame(std::string_view name, int size, int frame) {
    return m_state->get(name, size, frame, false);
  }
  std::optional<SvgCursorTheme::Image> SvgCursorAsync::xwaylandImage(std::string_view name, int size) {
    return m_state->get(name, size, 0, true);
  }

  int runSvgCursorThemeWorker() {
    if (!svg_detail::configureWorker()) {
      return 1;
    }
    std::unique_ptr<SvgCursorTheme> theme;
    while (true) {
      char first;
      ssize_t count;
      do {
        count = recv(STDIN_FILENO, &first, 1, MSG_PEEK);
      } while (count < 0 && errno == EINTR);
      if (count <= 0) {
        return count == 0 ? 0 : 1;
      }
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kTimeoutMs);
      Request request;
      if (!svg_detail::transfer(STDIN_FILENO, &request, sizeof(request), false, deadline)
          || request.magic != kMagic
          || request.name.back() != '\0') {
        return 1;
      }
      Reply reply;
      std::optional<SvgCursorTheme::Image> image;
      if (request.operation == Operation::Load && theme == nullptr) {
        theme.reset(new SvgCursorTheme(request.name.data(), true));
        reply.status = theme->valid() && !theme->failed() ? Status::Loaded : Status::Failed;
      } else if (
          theme != nullptr
          && request.size > 0
          && request.frame >= 0
          && request.frame < static_cast<int>(SvgCursorLimits::framesPerCursor)
          && std::strlen(request.name.data()) <= 255
      ) {
        if (request.operation == Operation::Image) {
          image = theme->imageFrame(request.name.data(), request.size, request.frame);
        } else if (request.operation == Operation::Raw) {
          image = theme->xwaylandImage(request.name.data(), request.size);
        } else {
          return 1;
        }
        if (image) {
          reply.status = Status::Image;
          reply.cacheId = image->cacheId;
          reply.width = image->pixelWidth;
          reply.height = image->pixelHeight;
          reply.hotspotX = image->hotspotX;
          reply.hotspotY = image->hotspotY;
          reply.scale = image->scale;
          reply.frame = image->frame;
          reply.frameCount = image->frameCount;
          reply.delay = image->frameDelayMs;
        }
      } else {
        return 1;
      }
      if (!svg_detail::transfer(STDIN_FILENO, &reply, sizeof(reply), true, deadline)) {
        return 1;
      }
      if (image) {
        void* data = nullptr;
        uint32_t format = 0;
        size_t stride = 0;
        if (!wlr_buffer_begin_data_ptr_access(
                image->buffer.get(), WLR_BUFFER_DATA_PTR_ACCESS_READ, &data, &format, &stride
            )) {
          return 1;
        }
        bool sent = true;
        for (int row = 0; row < reply.height && sent; ++row) {
          sent = svg_detail::transfer(
              STDIN_FILENO, static_cast<unsigned char*>(data) + row * stride, static_cast<size_t>(reply.width) * 4,
              true, deadline
          );
        }
        wlr_buffer_end_data_ptr_access(image->buffer.get());
        if (!sent) {
          return 1;
        }
      }
    }
  }
} // namespace umbriel
