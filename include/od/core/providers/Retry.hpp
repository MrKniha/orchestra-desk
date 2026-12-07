#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string_view>

namespace od::core::providers {

// Exponential backoff with full jitter for 429 / 5xx / network errors (spec 6.3).
struct RetryPolicy {
  int maxAttempts = 4;  // including the first
  std::chrono::milliseconds baseDelay{500};
  std::chrono::milliseconds maxDelay{30000};

  [[nodiscard]] static bool isRetryableStatus(int httpStatus) noexcept;

  // Delay before attempt `attempt + 1` (attempt counts from 1), or nullopt to give up.
  // Never retries once any stream event reached the caller: a retry would duplicate output or, later,
  // a tool call with side effects. `jitter01` is a uniform random number in [0, 1).
  [[nodiscard]] std::optional<std::chrono::milliseconds> nextDelay(int attempt, bool retryable, bool deliveredOutput,
                                                                   std::optional<std::chrono::milliseconds> retryAfter,
                                                                   double jitter01) const;
};

// Parses a Retry-After header: delta seconds or an HTTP-date relative to `nowUnixSeconds`.
[[nodiscard]] std::optional<std::chrono::milliseconds> parseRetryAfter(std::string_view value,
                                                                       std::int64_t nowUnixSeconds);

}  // namespace od::core::providers
