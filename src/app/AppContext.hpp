#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <spdlog/logger.h>

#include "od/core/config/ConfigStore.hpp"
#include "od/core/config/SecretStore.hpp"
#include "od/core/events/EventBus.hpp"
#include "od/core/providers/Provider.hpp"
#include "od/core/util/Clock.hpp"
#include "od/core/util/Uuid.hpp"
#include "od/infra/db/DbReadPool.hpp"
#include "od/infra/db/DbWriteQueue.hpp"
#include "od/infra/net/HttpClient.hpp"

namespace od::app {

struct AppOptions {
  std::filesystem::path dataDir;    // empty = QStandardPaths::AppDataLocation
  std::filesystem::path configDir;  // empty = QStandardPaths::AppConfigLocation
  std::string logLevel;             // empty = from config (CLI --log-level wins over config)
  std::string profile = "default";
  bool safeMode = false;  // --safe-mode: start without MCP servers and skills
  bool consoleLog = true;
  bool useOsKeychain = true;  // false = in-memory secrets (tests)
  core::config::EnvMap env = core::config::ConfigStore::processEnvironment();
};

// The one documented object-graph root (spec 3.3.3). Created once in main() and passed by
// reference; it has no static accessor. Services get their dependencies through constructors.
// Construction runs before the event loop starts, so its small synchronous I/O (config file,
// log directory, app.db migrations) never blocks a visible UI. Afterwards all DB writes go
// through the writer thread and all reads through the read pool.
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
  [[nodiscard]] std::filesystem::path appDbPath() const { return dataDir_ / "app.db"; }
  [[nodiscard]] const std::shared_ptr<spdlog::logger>& logger() const noexcept { return logger_; }
  [[nodiscard]] core::config::ConfigStore& config() noexcept { return *config_; }
  [[nodiscard]] const std::vector<std::string>& configProblems() const noexcept { return configProblems_; }
  [[nodiscard]] core::config::ISecretStore& secrets() noexcept { return *secrets_; }
  [[nodiscard]] core::events::EventBus& eventBus() noexcept { return *eventBus_; }
  [[nodiscard]] infra::db::DbWriteQueue& dbWriter() noexcept { return *dbWriter_; }
  [[nodiscard]] infra::db::DbReadPool& dbReader() noexcept { return *dbReader_; }
  [[nodiscard]] core::util::UuidV7Generator& ids() noexcept { return *ids_; }
  [[nodiscard]] const core::util::IClock& clock() const noexcept { return clock_; }
  [[nodiscard]] core::providers::ProviderRegistry& providers() noexcept { return *providers_; }

 private:
  AppOptions options_;
  std::filesystem::path dataDir_;
  std::filesystem::path configDir_;
  core::util::SystemClock clock_;
  std::unique_ptr<core::util::UuidV7Generator> ids_;
  std::unique_ptr<core::config::ConfigStore> config_;
  std::vector<std::string> configProblems_;
  std::shared_ptr<spdlog::logger> logger_;
  std::unique_ptr<core::config::ISecretStore> secrets_;
  // Declared before the bus: the bus's sink posts to the writer, so the bus must die first.
  std::unique_ptr<infra::db::DbWriteQueue> dbWriter_;
  std::unique_ptr<infra::db::DbReadPool> dbReader_;
  std::unique_ptr<core::events::EventBus> eventBus_;
  std::unique_ptr<infra::net::QtHttpClient> httpClient_;  // network thread; outlives the providers
  std::unique_ptr<core::providers::ProviderRegistry> providers_;
};

}  // namespace od::app
