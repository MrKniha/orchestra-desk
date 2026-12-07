#include "od/infra/logging/JsonFormatter.hpp"

#include <chrono>
#include <string>

#include <fmt/chrono.h>
#include <nlohmann/json.hpp>
#include <spdlog/details/log_msg.h>

namespace od::infra::logging {

void JsonFormatter::format(const spdlog::details::log_msg& msg, spdlog::memory_buf_t& dest) {
  const auto micros = std::chrono::time_point_cast<std::chrono::microseconds>(msg.time).time_since_epoch().count();
  const auto level = spdlog::level::to_string_view(msg.level);
  const nlohmann::json j{
      {"ts_us", micros},
      {"level", std::string(level.data(), level.size())},
      {"logger", std::string(msg.logger_name.data(), msg.logger_name.size())},
      {"thread", msg.thread_id},
      {"msg", std::string(msg.payload.data(), msg.payload.size())},
  };
  // replace: invalid UTF-8 in a message must not throw inside the logging path.
  const std::string line = j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
  dest.append(line.data(), line.data() + line.size());
  dest.push_back('\n');
}

std::unique_ptr<spdlog::formatter> JsonFormatter::clone() const {
  return std::make_unique<JsonFormatter>();
}

}  // namespace od::infra::logging
