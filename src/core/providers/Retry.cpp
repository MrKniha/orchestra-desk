#include "od/core/providers/Retry.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>

#include <QByteArray>
#include <QDateTime>
#include <QString>

namespace od::core::providers {

bool RetryPolicy::isRetryableStatus(int httpStatus) noexcept {
  return httpStatus == 408 || httpStatus == 409 || httpStatus == 429 || httpStatus == 529 ||
         (httpStatus >= 500 && httpStatus <= 599);
}

std::optional<std::chrono::milliseconds> RetryPolicy::nextDelay(int attempt, bool retryable, bool deliveredOutput,
                                                                std::optional<std::chrono::milliseconds> retryAfter,
                                                                double jitter01) const {
  if (!retryable || deliveredOutput || attempt >= maxAttempts) {
    return std::nullopt;
  }
  if (retryAfter) {
    // The server knows best; honour it even above maxDelay, but not absurd values.
    return std::min(*retryAfter, std::chrono::milliseconds(5 * 60 * 1000));
  }
  const double cap = std::min(static_cast<double>(maxDelay.count()),
                              static_cast<double>(baseDelay.count()) * std::pow(2.0, attempt - 1));
  const double clamped = std::clamp(jitter01, 0.0, 1.0);
  // Full jitter, but never less than a tenth of the cap so retries do not stampede.
  const double ms = cap * (0.1 + 0.9 * clamped);
  return std::chrono::milliseconds(static_cast<std::int64_t>(ms));
}

std::optional<std::chrono::milliseconds> parseRetryAfter(std::string_view value, std::int64_t nowUnixSeconds) {
  while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front())) != 0) {
    value.remove_prefix(1);
  }
  while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back())) != 0) {
    value.remove_suffix(1);
  }
  if (value.empty()) {
    return std::nullopt;
  }
  if (std::isdigit(static_cast<unsigned char>(value.front())) != 0) {
    // Digits with an optional fraction only. Not std::from_chars: Apple's libc++ has no floating-point overload.
    const bool plain = std::all_of(value.begin(), value.end(),
                                   [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0 || c == '.'; });
    bool ok = false;
    const double seconds = QByteArray(value.data(), static_cast<qsizetype>(value.size())).toDouble(&ok);
    if (!plain || !ok || seconds < 0 || seconds > 86400) {
      return std::nullopt;
    }
    return std::chrono::milliseconds(static_cast<std::int64_t>(seconds * 1000.0));
  }
  QString text = QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
  if (text.endsWith(QLatin1String(" GMT"))) {
    text.replace(text.size() - 3, 3, QStringLiteral("+0000"));  // IMF-fixdate; not every Qt accepts "GMT"
  }
  const QDateTime at = QDateTime::fromString(text, Qt::RFC2822Date);
  if (!at.isValid()) {
    return std::nullopt;
  }
  const std::int64_t delta = at.toSecsSinceEpoch() - nowUnixSeconds;
  return std::chrono::milliseconds(std::max<std::int64_t>(0, delta) * 1000);
}

}  // namespace od::core::providers
