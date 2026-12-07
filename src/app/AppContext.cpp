#include "AppContext.hpp"

#include <QStandardPaths>

#include "od/core/BuildInfo.hpp"
#include "od/infra/logging/Log.hpp"

namespace od::app {
namespace {

std::filesystem::path resolveDataDir(const AppOptions& options) {
  std::filesystem::path base = options.dataDir;
  if (base.empty()) {
    base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation).toStdString();
  }
  // Profiles keep separate data side by side (--profile).
  return options.profile == "default" ? base : base / "profiles" / options.profile;
}

}  // namespace

AppContext::AppContext(AppOptions options) : options_(std::move(options)), dataDir_(resolveDataDir(options_)) {
  infra::logging::LogConfig cfg;
  cfg.directory = logDir();
  cfg.level = infra::logging::parseLevel(options_.logLevel);
  cfg.console = options_.consoleLog;
  logger_ = infra::logging::createLogger("app", cfg);
  logger_->info("{} {} ({}) starting, profile={}, safe_mode={}", core::build::kAppName, core::build::kVersion,
                core::build::kGitHash, options_.profile, options_.safeMode);
}

AppContext::~AppContext() {
  if (logger_) {
    logger_->info("shutdown");
    logger_->flush();
  }
}

}  // namespace od::app
