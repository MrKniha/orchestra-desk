#pragma once

#include <memory>

#include <spdlog/formatter.h>

namespace od::infra::logging {

// One JSON object per line: {"ts","level","logger","thread","msg"} (structured logs, spec 3.1).
class JsonFormatter final : public spdlog::formatter {
 public:
  void format(const spdlog::details::log_msg& msg, spdlog::memory_buf_t& dest) override;
  [[nodiscard]] std::unique_ptr<spdlog::formatter> clone() const override;
};

}  // namespace od::infra::logging
