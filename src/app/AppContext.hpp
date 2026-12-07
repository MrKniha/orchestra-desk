#pragma once

#include <filesystem>
#include <memory>
#include <string>

#include <spdlog/logger.h>

namespace od::app {

struct AppOptions {
  std::filesystem::path dataDir;  // empty = QStandardPaths::AppDataLocation
  std::string logLevel = "info";
  std::string profile = "default";
  bool safeMode = false;  // --safe-mode: start without MCP servers and skills
  bool consoleLog = true;
};

// The one documented object-graph root (spec 3.3.3). Created once in main() and passed by
// reference; it has no static accessor. Services get their dependencies through constructors.
class AppContext {
 public:
  explicit AppContext(AppOptions options);
  ~AppContext();

  AppContext(const AppContext&) = delete;
  AppContext& operator=(const AppContext&) = delete;
  AppContext(AppContext&&) = delete;
  AppContext& operator=(AppContext&&) = delete;

  [[nodiscard]] const AppOptions& options() const noexcept { return options_; }
  [[nodiscard]] const std::filesystem::path& dataDir() const noexcept { return dataDir_; }
  [[nodiscard]] std::filesystem::path logDir() const { return dataDir_ / "logs"; }
  [[nodiscard]] const std::shared_ptr<spdlog::logger>& logger() const noexcept { return logger_; }

 private:
  AppOptions options_;
  std::filesystem::path dataDir_;
  std::shared_ptr<spdlog::logger> logger_;
};

}  // namespace od::app
