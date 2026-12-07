#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>

namespace od::core::util {

// Injectable time source (spec 9.4: deterministic runs need injectable clocks).
class IClock {
 public:
  virtual ~IClock() = default;
  [[nodiscard]] virtual std::int64_t wallTimeUs() const = 0;       // since Unix epoch
  [[nodiscard]] virtual std::int64_t monotonicTimeUs() const = 0;  // steady, arbitrary origin
};

class SystemClock final : public IClock {
 public:
  [[nodiscard]] std::int64_t wallTimeUs() const override {
    using namespace std::chrono;
    return duration_cast<microseconds>(system_clock::now().time_since_epoch()).count();
  }
  [[nodiscard]] std::int64_t monotonicTimeUs() const override {
    using namespace std::chrono;
    return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
  }
};

// Test clock: time moves only when advanced.
class ManualClock final : public IClock {
 public:
  explicit ManualClock(std::int64_t wallUs = 1'700'000'000'000'000) : wall_(wallUs) {}
  [[nodiscard]] std::int64_t wallTimeUs() const override { return wall_.load(); }
  [[nodiscard]] std::int64_t monotonicTimeUs() const override { return mono_.load(); }
  void advanceUs(std::int64_t us) {
    wall_ += us;
    mono_ += us;
  }

 private:
  std::atomic<std::int64_t> wall_;
  std::atomic<std::int64_t> mono_{0};
};

}  // namespace od::core::util
