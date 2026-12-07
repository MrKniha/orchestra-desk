#include "od/infra/logging/Log.hpp"

#include <spdlog/sinks/rotating_file_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>

#include "od/infra/logging/JsonFormatter.hpp"
#include "od/infra/logging/RedactingSink.hpp"
#include "od/infra/logging/Redactor.hpp"

namespace od::infra::logging {

std::shared_ptr<spdlog::logger> createLogger(const std::string& name, const LogConfig& config) {
  auto redactor = std::make_shared<const Redactor>(config.knownSecrets);
  std::vector<spdlog::sink_ptr> sinks;

  if (config.console) {
    auto console = std::make_shared<spdlog::sinks::stderr_color_sink_mt>();
    console->set_pattern("%H:%M:%S.%e %^%-5l%$ [%n] %v");
    sinks.push_back(std::make_shared<RedactingSinkMt>(std::move(console), redactor));
  }

  if (!config.directory.empty()) {
    std::filesystem::create_directories(config.directory);
    auto file = std::make_shared<spdlog::sinks::rotating_file_sink_mt>((config.directory / config.baseName).string(),
                                                                       config.maxFileBytes, config.maxFiles);
    file->set_formatter(std::make_unique<JsonFormatter>());
    sinks.push_back(std::make_shared<RedactingSinkMt>(std::move(file), redactor));
  }

  auto logger = std::make_shared<spdlog::logger>(name, sinks.begin(), sinks.end());
  logger->set_level(config.level);
  logger->flush_on(spdlog::level::warn);
  return logger;
}

spdlog::level::level_enum parseLevel(const std::string& text) {
  const auto level = spdlog::level::from_str(text);
  // from_str returns off for unknown names; only honour off when asked for explicitly.
  return (level == spdlog::level::off && text != "off") ? spdlog::level::info : level;
}

}  // namespace od::infra::logging
