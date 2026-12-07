#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <spdlog/common.h>
#include <spdlog/logger.h>

namespace od::infra::logging {

struct LogConfig {
  std::filesystem::path directory;  // empty = no file sink
  std::string baseName = "orchestra-desk.log";
  spdlog::level::level_enum level = spdlog::level::info;
  bool console = true;
  std::size_t maxFileBytes = std::size_t{10} * 1024 * 1024;  // spec 14.6: 10 x 10 MB
  std::size_t maxFiles = 10;
  std::vector<std::string> knownSecrets;
};

// Builds a logger whose every sink is wrapped in RedactingSink. The logger is not registered
// in spdlog's global registry: owners pass it on explicitly (ADR-0002, no global singletons).
[[nodiscard]] std::shared_ptr<spdlog::logger> createLogger(const std::string& name, const LogConfig& config);

// Parses "trace|debug|info|warn|error|critical|off"; returns info for unknown input.
[[nodiscard]] spdlog::level::level_enum parseLevel(const std::string& text);

}  // namespace od::infra::logging
