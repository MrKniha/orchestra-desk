#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include <QObject>

namespace od::app {

// Spec 12.2.1: watches the GUI thread from a helper thread. Every `interval` it posts an empty call to the GUI
// event loop; when the call has not run within `threshold`, it captures the GUI thread's stack (Linux and macOS)
// and, once the loop runs again, reports how long it was blocked. Debug builds start it (Shell); OD_WATCHDOG=1
// starts it in release builds too.
class UiWatchdog final {
 public:
  struct Stall {
    std::int64_t ms = 0;
    std::string stack;  // empty where the platform cannot capture it
  };

  // Construct and start on the GUI thread. `report` runs on the watchdog thread.
  explicit UiWatchdog(std::function<void(const Stall&)> report,
                      std::chrono::milliseconds threshold = std::chrono::milliseconds(50),
                      std::chrono::milliseconds interval = std::chrono::milliseconds(20));
  ~UiWatchdog();
  UiWatchdog(const UiWatchdog&) = delete;
  UiWatchdog& operator=(const UiWatchdog&) = delete;

  [[nodiscard]] std::uint64_t stalls() const noexcept { return stalls_.load(); }

  // Whether the build or the environment asks for it.
  [[nodiscard]] static bool wanted();

 private:
  void run();

  std::function<void(const Stall&)> report_;
  std::chrono::milliseconds threshold_;
  std::chrono::milliseconds interval_;
  std::unique_ptr<QObject> target_;  // lives on the GUI thread; queued calls die with it
  std::atomic<std::uint64_t> acked_{0};
  std::atomic<std::uint64_t> stalls_{0};
  std::mutex mutex_;
  std::condition_variable wake_;
  bool stop_ = false;
#if defined(__linux__) || defined(__APPLE__)
  unsigned long guiThread_ = 0;  // pthread_t
#endif
  std::thread thread_;
};

}  // namespace od::app
