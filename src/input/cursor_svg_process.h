#pragma once

#include <chrono>
#include <cstddef>

namespace umbriel::svg_detail {
  // Private self-exec transport shared by the synchronous loader tests and the
  // event-loop provider. launch/receive/stop(false) never wait for the child.
  class Process {
  public:
    ~Process();
    Process() = default;
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;
    bool launch(const char* mode);
    bool receive();
    void stop(bool wait = false);
    bool failed() const;
    int socket() const { return m_socket; }

  private:
    int m_socket = -1;
    int m_process = -1;
    int m_pid = -1;
  };
  bool ready(int fd, short events, std::chrono::steady_clock::time_point deadline);
  bool transfer(int fd, void* bytes, size_t size, bool sending, std::chrono::steady_clock::time_point deadline);
  bool configureWorker();
} // namespace umbriel::svg_detail
