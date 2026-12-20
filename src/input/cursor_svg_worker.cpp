#include "input/cursor_svg_worker.h"

// clang-format off
#include <cairo.h>
#include <librsvg/rsvg.h>
// clang-format on

#include "core/log.h"
#include "core/process.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <poll.h>
#include <string>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

namespace umbriel {
  namespace {
    constexpr Logger kLog("cursor-svg-worker");
    using Clock = std::chrono::steady_clock;
    constexpr auto kTimeout = std::chrono::seconds(2);
    constexpr uint32_t kMagic = 0x53564731;

    struct Request {
      uint32_t magic = kMagic;
      uint32_t bytes = 0;
      uint32_t width = 0;
      uint32_t height = 0;
      uint32_t scalable = 0;
    };

    struct Reply {
      uint32_t magic = kMagic;
      uint32_t ok = 0;
      double width = 0;
      double height = 0;
    };

    bool ready(int fd, short events, Clock::time_point deadline) {
      while (true) {
        const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now()).count();
        if (remaining <= 0) {
          return false;
        }
        pollfd descriptor{fd, events, 0};
        const int result = poll(&descriptor, 1, static_cast<int>(remaining));
        if (result >= 0) {
          return result > 0 && (descriptor.revents & events) != 0;
        }
        if (errno != EINTR) {
          return false;
        }
      }
    }

    bool transfer(int fd, void* bytes, size_t size, bool sending, Clock::time_point deadline) {
      auto* data = static_cast<unsigned char*>(bytes);
      while (size > 0) {
        if (!ready(fd, sending ? POLLOUT : POLLIN, deadline)) {
          return false;
        }
        const ssize_t count =
            sending ? send(fd, data, size, MSG_NOSIGNAL | MSG_DONTWAIT) : recv(fd, data, size, MSG_DONTWAIT);
        if (count < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) {
          continue;
        }
        if (count <= 0) {
          return false;
        }
        data += count;
        size -= static_cast<size_t>(count);
      }
      return true;
    }

    // The child sends a descriptor for itself before exec. Opening its PID in
    // the parent would race the compositor's global SIGCHLD reaper. A pidfd
    // remains safe to signal even after that reaper has collected the child.
    bool sendProcess(int socket) {
      const int process = static_cast<int>(syscall(SYS_pidfd_open, getpid(), 0));
      if (process < 0) {
        return false;
      }
      char byte = 0;
      iovec vector{&byte, 1};
      alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))]{};
      msghdr message{};
      message.msg_iov = &vector;
      message.msg_iovlen = 1;
      message.msg_control = control;
      message.msg_controllen = sizeof(control);
      cmsghdr* header = CMSG_FIRSTHDR(&message);
      header->cmsg_level = SOL_SOCKET;
      header->cmsg_type = SCM_RIGHTS;
      header->cmsg_len = CMSG_LEN(sizeof(int));
      std::memcpy(CMSG_DATA(header), &process, sizeof(process));
      const bool sent = sendmsg(socket, &message, MSG_NOSIGNAL) == 1;
      close(process);
      return sent;
    }

    int receiveProcess(int socket, Clock::time_point deadline) {
      if (!ready(socket, POLLIN, deadline)) {
        return -1;
      }
      char byte = 0;
      iovec vector{&byte, 1};
      alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))]{};
      msghdr message{};
      message.msg_iov = &vector;
      message.msg_iovlen = 1;
      message.msg_control = control;
      message.msg_controllen = sizeof(control);
      ssize_t count;
      do {
        count = recvmsg(socket, &message, MSG_CMSG_CLOEXEC | MSG_DONTWAIT);
      } while (count < 0 && errno == EINTR && Clock::now() < deadline);
      const cmsghdr* header = CMSG_FIRSTHDR(&message);
      if (count != 1
          || header == nullptr
          || header->cmsg_level != SOL_SOCKET
          || header->cmsg_type != SCM_RIGHTS
          || header->cmsg_len != CMSG_LEN(sizeof(int))) {
        return -1;
      }
      int process = -1;
      std::memcpy(&process, CMSG_DATA(header), sizeof(process));
      return process;
    }

    bool validSize(uint32_t width, uint32_t height) {
      return (width == 0 && height == 0)
          || (width > 0
              && height > 0
              && width <= SvgCursorWorker::kMaxRasterSide
              && height <= SvgCursorWorker::kMaxRasterSide);
    }

    bool dimensions(RsvgHandle* handle, bool scalable, Reply& reply) {
      rsvg_handle_set_dpi(handle, 96);
      gboolean hasViewBox = false;
      RsvgRectangle viewBox{};
      rsvg_handle_get_intrinsic_dimensions(handle, nullptr, nullptr, nullptr, nullptr, &hasViewBox, &viewBox);
      if (!scalable || !rsvg_handle_get_intrinsic_size_in_pixels(handle, &reply.width, &reply.height)) {
        if (hasViewBox) {
          reply.width = viewBox.width;
          reply.height = viewBox.height;
        } else if (!rsvg_handle_get_intrinsic_size_in_pixels(handle, &reply.width, &reply.height)) {
          return false;
        }
      }
      return std::isfinite(reply.width) && std::isfinite(reply.height) && reply.width > 0 && reply.height > 0;
    }
  } // namespace

  SvgCursorWorker::~SvgCursorWorker() { stop(); }

  bool SvgCursorWorker::failed() const {
    if (m_failed) {
      return true;
    }
    if (m_process >= 0) {
      pollfd descriptor{m_process, POLLIN, 0};
      return poll(&descriptor, 1, 0) > 0 && (descriptor.revents & (POLLIN | POLLHUP)) != 0;
    }
    return false;
  }

  bool SvgCursorWorker::start(Clock::time_point deadline) {
    int channel[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, channel) != 0) {
      return false;
    }
    const pid_t parent = getpid();
    const pid_t child = fork();
    if (child == 0) {
      resetChildSignalState();
      // Bound even a failed startup before the parent receives the pidfd.
      alarm(2);
      if (prctl(PR_SET_PDEATHSIG, SIGKILL) != 0
          || getppid() != parent
          || !sendProcess(channel[1])
          || dup2(channel[1], STDIN_FILENO) < 0
          || !closeChildFileDescriptors()) {
        _exit(1);
      }
      execl("/proc/self/exe", "umbriel", "--cursor-svg-worker", nullptr);
      _exit(1);
    }
    close(channel[1]);
    m_socket = channel[0];
    m_pid = child;
    if (child < 0) {
      return false;
    }
    m_process = receiveProcess(m_socket, deadline);
    return m_process >= 0;
  }

  void SvgCursorWorker::stop() {
    if (m_socket >= 0) {
      close(m_socket);
      m_socket = -1;
    }
    if (m_process >= 0) {
      syscall(SYS_pidfd_send_signal, m_process, SIGKILL, nullptr, 0);
      // Bound teardown as well; the global reaper collects a slow exit later.
      ready(m_process, POLLIN, Clock::now() + std::chrono::milliseconds(100));
      close(m_process);
      m_process = -1;
    }
    if (m_pid > 0) {
      while (waitpid(m_pid, nullptr, WNOHANG) < 0 && errno == EINTR) {
      }
      m_pid = -1;
    }
  }

  std::optional<SvgCursorWorker::Result>
  SvgCursorWorker::request(std::string_view svg, bool scalable, int width, int height, Clock::time_point deadline) {
    if (m_failed
        || svg.empty()
        || svg.size() > kMaxSourceBytes
        || width < 0
        || height < 0
        || !validSize(width, height)) {
      return std::nullopt;
    }
    auto fail = [&]() -> std::optional<Result> {
      kLog.warn("SVG worker failed or timed out; using Xcursor for uncached images until theme reload");
      m_failed = true;
      stop();
      return std::nullopt;
    };
    deadline = std::min(deadline, Clock::now() + kTimeout);
    if (Clock::now() >= deadline || (m_socket < 0 && !start(deadline))) {
      return fail();
    }
    Request request{
        kMagic, static_cast<uint32_t>(svg.size()), static_cast<uint32_t>(width), static_cast<uint32_t>(height),
        scalable ? 1U : 0U
    };
    Reply reply{};
    if (!transfer(m_socket, &request, sizeof(request), true, deadline)
        || !transfer(m_socket, const_cast<char*>(svg.data()), svg.size(), true, deadline)
        || !transfer(m_socket, &reply, sizeof(reply), false, deadline)
        || reply.magic != kMagic
        || reply.ok > 1) {
      return fail();
    }
    if (!reply.ok) {
      return std::nullopt;
    }
    if (!std::isfinite(reply.width) || !std::isfinite(reply.height) || reply.width <= 0 || reply.height <= 0) {
      return fail();
    }
    Result result{reply.width, reply.height, {}};
    result.pixels.resize(static_cast<size_t>(width) * height * 4);
    if (!transfer(m_socket, result.pixels.data(), result.pixels.size(), false, deadline)) {
      return fail();
    }
    return result;
  }

  int runSvgCursorWorker() {
    alarm(0);
    // Set only in the exec'd helper, before librsvg initializes Rayon. A cursor
    // filter must not grow a CPU-sized pool or its per-thread allocator arenas.
    if (setenv("RAYON_NUM_THREADS", "2", 1) != 0) {
      return 1;
    }
#ifndef UMBRIEL_ADDRESS_SANITIZED
    // ASan reserves a very large shadow mapping before main. Applying an
    // address-space cap there would prevent every subsequent allocation.
    rlimit limit{};
    if (getrlimit(RLIMIT_AS, &limit) != 0) {
      return 1;
    }
    constexpr rlim_t kAddressSpace = 1024ULL * 1024 * 1024;
    limit.rlim_cur = std::min(limit.rlim_cur, kAddressSpace);
    limit.rlim_max = std::min(limit.rlim_max, kAddressSpace);
    if (setrlimit(RLIMIT_AS, &limit) != 0) {
      return 1;
    }
#endif
    while (true) {
      Request request{};
      // Idle until a request or EOF. Parent death kills the worker even while
      // librsvg is busy, and all compositor descriptors were closed before exec.
      char first;
      ssize_t count;
      do {
        count = recv(STDIN_FILENO, &first, 1, MSG_PEEK);
      } while (count < 0 && errno == EINTR);
      if (count <= 0) {
        return count == 0 ? 0 : 1;
      }
      const auto deadline = Clock::now() + kTimeout;
      if (!transfer(STDIN_FILENO, &request, sizeof(request), false, deadline)
          || request.magic != kMagic
          || request.bytes == 0
          || request.bytes > SvgCursorWorker::kMaxSourceBytes
          || request.scalable > 1
          || !validSize(request.width, request.height)) {
        return 1;
      }
      std::string svg(request.bytes, '\0');
      if (!transfer(STDIN_FILENO, svg.data(), svg.size(), false, deadline)) {
        return 1;
      }
      Reply reply{};
      RsvgHandle* handle = rsvg_handle_new_from_data(reinterpret_cast<const guint8*>(svg.data()), svg.size(), nullptr);
      cairo_surface_t* surface = nullptr;
      if (handle != nullptr && dimensions(handle, request.scalable != 0, reply)) {
        reply.ok = 1;
        if (request.width > 0) {
          surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, request.width, request.height);
          cairo_t* cr = cairo_create(surface);
          const RsvgRectangle viewport{0, 0, static_cast<double>(request.width), static_cast<double>(request.height)};
          reply.ok =
              rsvg_handle_render_document(handle, cr, &viewport, nullptr) && cairo_status(cr) == CAIRO_STATUS_SUCCESS;
          cairo_destroy(cr);
          cairo_surface_flush(surface);
        }
      }
      if (handle != nullptr) {
        g_object_unref(handle);
      }
      bool sent = transfer(STDIN_FILENO, &reply, sizeof(reply), true, deadline);
      if (sent && reply.ok && surface != nullptr) {
        sent = transfer(
            STDIN_FILENO, cairo_image_surface_get_data(surface),
            static_cast<size_t>(request.width) * request.height * 4, true, deadline
        );
      }
      if (surface != nullptr) {
        cairo_surface_destroy(surface);
      }
      if (!sent) {
        return 1;
      }
    }
  }
} // namespace umbriel
