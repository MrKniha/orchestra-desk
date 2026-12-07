#include "od/core/util/Uuid.hpp"

#include <array>

namespace od::core::util {

UuidV7Generator::UuidV7Generator(const IClock& clock, std::uint64_t seed) : clock_(clock), rng_(seed) {}

std::string UuidV7Generator::next() {
  const std::lock_guard lock(mutex_);
  std::int64_t ms = clock_.wallTimeUs() / 1000;
  if (ms <= lastMs_) {
    ms = lastMs_;  // clock went back or same ms: keep order via the counter
    if (++counter_ > 0xFFFU) {
      ++ms;  // counter exhausted: borrow the next millisecond
      counter_ = 0;
    }
  } else {
    counter_ = static_cast<std::uint32_t>(rng_() & 0x3FFU);  // random start, leaves headroom
  }
  lastMs_ = ms;

  std::array<std::uint8_t, 16> b{};
  const auto ums = static_cast<std::uint64_t>(ms);
  for (int i = 0; i < 6; ++i) {
    b[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(ums >> (8 * (5 - i)));
  }
  b[6] = static_cast<std::uint8_t>(0x70U | ((counter_ >> 8) & 0x0FU));
  b[7] = static_cast<std::uint8_t>(counter_ & 0xFFU);
  const std::uint64_t r = rng_();
  for (std::size_t i = 8; i < 16; ++i) {
    b[i] = static_cast<std::uint8_t>(r >> (8 * (i - 8)));
  }
  b[8] = static_cast<std::uint8_t>((b[8] & 0x3FU) | 0x80U);  // variant 10xx

  static constexpr char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(36);
  for (std::size_t i = 0; i < 16; ++i) {
    if (i == 4 || i == 6 || i == 8 || i == 10) {
      out.push_back('-');
    }
    out.push_back(kHex[b[i] >> 4]);
    out.push_back(kHex[b[i] & 0x0F]);
  }
  return out;
}

bool isUuidV7(const std::string& text) {
  if (text.size() != 36 || text[8] != '-' || text[13] != '-' || text[18] != '-' || text[23] != '-') {
    return false;
  }
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      continue;
    }
    const char c = text[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
      return false;
    }
  }
  const char variant = text[19];
  return text[14] == '7' && (variant == '8' || variant == '9' || variant == 'a' || variant == 'b');
}

}  // namespace od::core::util
