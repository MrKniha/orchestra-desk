#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <spdlog/logger.h>

#include "od/core/config/ConfigStore.hpp"
#include "od/core/config/SecretStore.hpp"
#include "od/core/events/EventBus.hpp"
#include "od/core/providers/Provider.hpp"
#include "od/core/tools/ToolExecutor.hpp"
#include "od/core/util/Clock.hpp"
#include "od/core/util/Uuid.hpp"
#include "od/infra/db/DbReadPool.hpp"
#include "od/infra/db/DbWriteQueue.hpp"
#include "od/infra/net/HttpClient.hpp"
#include "od/infra/sandbox/Sandbox.hpp"
#include "od/infra/skills/SkillStore.hpp"

#include "AgentManager.hpp"
#include "McpManager.hpp"
#include "ProjectsManager.hpp"

namespace od::app {

struct AppOptions {
  std::filesystem::path dataDir;    // empty = QStandardPaths::AppDataLocation
  std::filesystem::path configDir;  // empty = QStandardPaths::AppConfigLocation
  std::string logLevel;             // empty = from config (CLI --log-level wins over config)
  std::string profile = "default";
  bool safeMode = false;     // --safe-mode: start without MCP servers and skills
  bool interactive = false;  // the real app (main): first-run onboarding and the automatic update check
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
  // Writes a copy of the config on a pool thread (the GUI thread never does file I/O, spec 3.3.1). Saves are
  // serialized and an older snapshot never overwrites a newer one.
  void saveConfigAsync();
  [[nodiscard]] const std::vector<std::string>& configProblems() const noexcept { return configProblems_; }
  [[nodiscard]] core::config::ISecretStore& secrets() noexcept { return *secrets_; }
  [[nodiscard]] core::events::EventBus& eventBus() noexcept { return *eventBus_; }
  [[nodiscard]] infra::db::DbWriteQueue& dbWriter() noexcept { return *dbWriter_; }
  [[nodiscard]] infra::db::DbReadPool& dbReader() noexcept { return *dbReader_; }
  [[nodiscard]] core::util::UuidV7Generator& ids() noexcept { return *ids_; }
  [[nodiscard]] const core::util::IClock& clock() const noexcept { return clock_; }
  [[nodiscard]] core::providers::ProviderRegistry& providers() noexcept { return *providers_; }
  [[nodiscard]] infra::net::IHttpClient& http() noexcept { return *httpClient_; }
  // Tools (M4): built-ins, the executor with its policy from the config, and the folder they work in.
  [[nodiscard]] core::tools::ToolRegistry& tools() noexcept { return *tools_; }
  [[nodiscard]] core::tools::ToolExecutor& toolExecutor() noexcept { return *toolExecutor_; }
  [[nodiscard]] const core::tools::ToolContext& toolContext() const noexcept { return toolContext_; }
  [[nodiscard]] const infra::sandbox::ISandbox& sandbox() const noexcept { return *sandbox_; }
  // MCP servers (M5). Not connected until startMcp() (the shell calls it; --safe-mode skips it).
  [[nodiscard]] McpManager& mcp() noexcept { return *mcp_; }
  // Skills library (M6). Its methods do file I/O: call them off the GUI thread, except list()/find().
  [[nodiscard]] infra::skills::SkillStore& skills() noexcept { return *skills_; }
  // Projects (M7). Opening a project routes its events and audit records to its project.db.
  [[nodiscard]] ProjectsManager& projects() noexcept { return *projects_; }
  [[nodiscard]] const std::filesystem::path& projectsRoot() const noexcept { return projectsRoot_; }
  // Installs (or refreshes) the permission policy of a project for the tool executor. GUI thread.
  void applyProjectPolicy(const core::projects::ProjectInfo& project);
  void startMcp();
  // Re-reads security.* from the config (after the settings dialog saved).
  void applySecurityConfig();
  // Spec 11.5: stops running tools, denies pending prompts, cancels model streams, and logs it (event + audit).
  void killSwitch();

  // Multi-agent orchestration (M8): one AgentManager per open project. GUI thread.
  [[nodiscard]] AgentManager* agentManager(const std::string& projectId);
  [[nodiscard]] std::vector<AgentManager*> agentManagers();
  // Creates the project's manager from what it left behind (AgentManager::loadSnapshot). Replaces an old one.
  AgentManager& startAgents(const ProjectSession& session, AgentManager::Snapshot snapshot);
  void stopAgents(const std::string& projectId);
  // Which provider serves agents of a model (empty = the active one), and the default model.
  void setAgentModels(std::function<core::providers::IModelProvider*(const std::string&)> providerFor,
                      std::function<std::string()> defaultModel);
  // The audit sink tools use: a project's records go to its project.db.
  [[nodiscard]] std::function<void(core::audit::AuditEntry)> auditSink();

 private:
  struct ConfigSaves {
    std::mutex mutex;
    std::uint64_t written = 0;
  };
  std::shared_ptr<ConfigSaves> configSaves_ = std::make_shared<ConfigSaves>();
  std::uint64_t configSaveSeq_ = 0;  // GUI thread only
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
  std::filesystem::path projectsRoot_;
  std::unique_ptr<ProjectsManager> projects_;  // its writers receive events from the bus: the bus dies first
  std::unique_ptr<core::events::EventBus> eventBus_;
  std::unique_ptr<infra::net::QtHttpClient> httpClient_;  // network thread; outlives the providers
  std::unique_ptr<core::providers::ProviderRegistry> providers_;
  std::unique_ptr<infra::sandbox::ISandbox> sandbox_;
  std::unique_ptr<infra::sandbox::ISandbox> unconfined_;
  std::unique_ptr<infra::skills::SkillStore> skills_;  // before the tools that use it
  std::unique_ptr<core::tools::ToolRegistry> tools_;
  std::unique_ptr<core::tools::ToolExecutor> toolExecutor_;  // before the bus and writer it uses: dies first
  core::tools::ToolContext toolContext_;
  std::unique_ptr<McpManager> mcp_;            // dies before the executor: ends MCP calls that tools wait for
  std::atomic<bool> allowUnsandboxed_{false};  // read by tools on worker threads
  core::permissions::Policy globalPolicy_;
  std::map<std::string, core::projects::ProjectInfo> projectPolicies_;  // projects whose policy is installed
  std::map<std::string, std::unique_ptr<AgentManager>> agents_;         // die before the executor
  std::function<core::providers::IModelProvider*(const std::string&)> agentProvider_;
  std::function<std::string()> agentModel_;
};

}  // namespace od::app
