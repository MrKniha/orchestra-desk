#pragma once

#include <cstdint>
#include <mutex>
#include <random>
#include <string>

#include "od/core/util/Clock.hpp"

namespace od::core::util {

// RFC 9562 UUIDv7: 48-bit Unix ms timestamp, then a 12-bit counter in rand_a so ids generated
// within one millisecond stay strictly increasing (events sort by id). Thread-safe.
class UuidV7Generator {
 public:
  UuidV7Generator(const IClock& clock, std::uint64_t seed);

  [[nodiscard]] std::string next();

 private:
  const IClock& clock_;
  std::mutex mutex_;
  std::mt19937_64 rng_;
  std::int64_t lastMs_ = -1;
  std::uint32_t counter_ = 0;
};

[[nodiscard]] bool isUuidV7(const std::string& text);

}  // namespace od::core::util
