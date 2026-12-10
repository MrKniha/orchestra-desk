#include "UiWatchdog.hpp"

#include <cstdlib>

#include <QMetaObject>
#include <QtGlobal>

#if defined(__linux__) || defined(__APPLE__)
#include <csignal>

#include <execinfo.h>
#include <pthread.h>
#endif

namespace od::app {

#if defined(__linux__) || defined(__APPLE__)
namespace {

// The GUI thread fills these in its signal handler; one capture at a time (the watchdog thread serialises them).
constexpr int kMaxFrames = 64;
void* g_frames[kMaxFrames];
std::atomic<int> g_frameCount{0};
std::atomic<bool> g_captured{false};

void captureHandler(int /*sig*/) {
  g_frameCount.store(backtrace(g_frames, kMaxFrames));
  g_captured.store(true);
}

void installHandler() {
  static const bool installed = [] {
    void* warm[1];
    (void)backtrace(warm, 1);  // the first call may allocate: not inside a signal handler
    struct sigaction sa {};
    sa.sa_handler = captureHandler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    return sigaction(SIGUSR2, &sa, nullptr) == 0;
  }();
  (void)installed;
}

std::string captureStack(pthread_t thread) {
  g_captured.store(false);
  if (pthread_kill(thread, SIGUSR2) != 0) return {};
  for (int i = 0; i < 100 && !g_captured.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  if (!g_captured.load()) return {};
  const int n = g_frameCount.load();
  char** symbols = backtrace_symbols(g_frames, n);
  if (symbols == nullptr) return {};
  std::string out;
  for (int i = 2; i < n; ++i) {  // skip the handler and the signal trampoline
    out += "  #" + std::to_string(i - 2) + " " + symbols[i] + "\n";
  }
  std::free(symbols);  // NOLINT: backtrace_symbols mallocs one block
  return out;
}

}  // namespace
#endif

bool UiWatchdog::wanted() {
  if (qEnvironmentVariableIsSet("OD_WATCHDOG")) return qgetenv("OD_WATCHDOG") == "1";
#ifdef NDEBUG
  return false;
#else
  return true;
#endif
}

UiWatchdog::UiWatchdog(std::function<void(const Stall&)> report, std::chrono::milliseconds threshold,
                       std::chrono::milliseconds interval)
    : report_(std::move(report)), threshold_(threshold), interval_(interval), target_(std::make_unique<QObject>()) {
#if defined(__linux__) || defined(__APPLE__)
  installHandler();
  guiThread_ = reinterpret_cast<unsigned long>(pthread_self());  // NOLINT: pthread_t is an integer or pointer
#endif
  thread_ = std::thread([this] { run(); });
}

UiWatchdog::~UiWatchdog() {
  {
    const std::lock_guard lock(mutex_);
    stop_ = true;
  }
  wake_.notify_all();
  thread_.join();
}

void UiWatchdog::run() {
  using Clock = std::chrono::steady_clock;
  std::uint64_t seq = 0;
  std::unique_lock lock(mutex_);
  while (!stop_) {
    const std::uint64_t mine = ++seq;
    QMetaObject::invokeMethod(target_.get(), [this, mine] { acked_.store(mine); }, Qt::QueuedConnection);
    const auto sent = Clock::now();
    std::string stack;
    bool captured = false;
    while (!stop_ && acked_.load() < mine) {
      wake_.wait_for(lock, std::chrono::milliseconds(5));
      if (!captured && Clock::now() - sent > threshold_) {
        captured = true;
#if defined(__linux__) || defined(__APPLE__)
        lock.unlock();
        stack = captureStack(reinterpret_cast<pthread_t>(guiThread_));  // NOLINT: see the constructor
        lock.lock();
#endif
      }
    }
    if (stop_) break;
    const auto blocked = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - sent);
    if (blocked > threshold_) {
      stalls_.fetch_add(1);
      lock.unlock();
      report_({blocked.count(), std::move(stack)});
      lock.lock();
    }
    wake_.wait_for(lock, interval_, [this] { return stop_; });
  }
}

}  // namespace od::app
