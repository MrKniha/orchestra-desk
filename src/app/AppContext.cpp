#include "AppContext.hpp"

#include <random>

#include <QStandardPaths>
#include <QThreadPool>

#include "od/core/BuildInfo.hpp"
#include "od/core/permissions/Permission.hpp"
#include "od/core/providers/MockProvider.hpp"
#include "od/infra/db/ActivityRepository.hpp"
#include "od/infra/db/AppSchema.hpp"
#include "od/infra/db/AuditRepository.hpp"
#include "od/infra/keychain/KeychainSecretStore.hpp"
#include "od/infra/logging/Log.hpp"
#include "od/infra/logging/Redactor.hpp"
#include "od/infra/mcp/McpTransports.hpp"
#include "od/infra/providers/HttpModelProvider.hpp"
#include "od/infra/skills/SkillTools.hpp"
#include "od/infra/tools/BuiltinTools.hpp"

namespace od::app {
namespace {

std::filesystem::path withProfile(std::filesystem::path base, QStandardPaths::StandardLocation location,
                                  const std::string& profile) {
  if (base.empty()) {
    base = QStandardPaths::writableLocation(location).toStdString();
  }
  // Profiles keep separate data side by side (--profile).
  return profile == "default" ? base : base / "profiles" / profile;
}

}  // namespace

AppContext::AppContext(AppOptions options)
    : options_(std::move(options)),
      dataDir_(withProfile(options_.dataDir, QStandardPaths::AppDataLocation, options_.profile)),
      configDir_(withProfile(options_.configDir.empty() ? options_.dataDir : options_.configDir,
                             QStandardPaths::AppConfigLocation, options_.profile)),
      ids_(std::make_unique<core::util::UuidV7Generator>(clock_, std::random_device{}())) {
  nlohmann::json cli = nlohmann::json::object();
  if (!options_.logLevel.empty()) {
    cli["logging"]["level"] = options_.logLevel;
  }
  config_ = std::make_unique<core::config::ConfigStore>(configDir_ / "config.json");
  configProblems_ = config_->load(options_.env, cli);

  infra::logging::LogConfig logCfg;
  logCfg.directory = logDir();
  logCfg.level = infra::logging::parseLevel(config_->get<std::string>("/logging/level"));
  logCfg.console = options_.consoleLog;
  logger_ = infra::logging::createLogger("app", logCfg);
  logger_->info("{} {} ({}) starting, profile={}, safe_mode={}", core::build::kAppName, core::build::kVersion,
                core::build::kGitHash, options_.profile, options_.safeMode);
  for (const auto& problem : configProblems_) {
    logger_->warn("config: {}", problem);
  }

  if (options_.useOsKeychain) {
    secrets_ = std::make_unique<infra::keychain::KeychainSecretStore>();
  } else {
    secrets_ = std::make_unique<core::config::InMemorySecretStore>();
  }

  // Schema first, synchronously, so readers and the writer never see a half-migrated database.
  std::filesystem::create_directories(dataDir_);
  {
    auto db = infra::db::Database::open(appDbPath());
    const int applied = infra::db::migrate(db, infra::db::appMigrations());
    logger_->info("app.db ready, schema v{} ({} migrations applied)", infra::db::schemaVersion(db), applied);
  }
  dbWriter_ = std::make_unique<infra::db::DbWriteQueue>(
      [path = appDbPath()] { return infra::db::Database::open(path); }, infra::db::DbWriteQueue::Options{},
      [logger = logger_](const std::string& error) { logger->error("{}", error); });
  dbReader_ = std::make_unique<infra::db::DbReadPool>(appDbPath());

  // Projects (spec 9.2): <Documents>/OrchestraDesk/Projects unless projects.root says otherwise; with an explicit
  // data folder (portable runs, tests) they stay inside it.
  projectsRoot_ = config_->get<std::string>("/projects/root");
  if (projectsRoot_.empty()) {
    projectsRoot_ =
        options_.dataDir.empty()
            ? std::filesystem::path(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation).toStdString()) /
                  "OrchestraDesk" / "Projects"
            : dataDir_ / "Projects";
  }
  projects_ = std::make_unique<ProjectsManager>(
      dataDir_ / "projects.json", projectsRoot_,
      [logger = logger_](const std::string& error) { logger->error("project db: {}", error); });
  for (const auto& problem : projects_->store().problems()) {
    logger_->warn("project {}", problem);
  }

  auto redactor = std::make_shared<const infra::logging::Redactor>();
  eventBus_ = std::make_unique<core::events::EventBus>(
      clock_, *ids_, [redactor](std::string_view text) { return redactor->redact(text); });
  eventBus_->addSink([writer = dbWriter_.get(), projects = projects_.get()](const core::events::ActivityEvent& event) {
    const auto project = projects->writerFor(event.projectId);
    (project ? project.get() : writer)->post([event](infra::db::Database& db) {
      infra::db::ActivityRepository::insert(db, event);
    });
  });

  // Model providers (spec 6). API keys are loaded from the keychain later by the app shell.
  httpClient_ = std::make_unique<infra::net::QtHttpClient>();
  providers_ = std::make_unique<core::providers::ProviderRegistry>();
  const auto& cfg = config_->effective()["providers"];
  const auto endpoint = [&](const char* id, const char* name) {
    const auto& e = cfg[id];
    return infra::providers::ProviderSettings{id, name, e.value("baseUrl", ""), e.value("model", ""),
                                              cfg.value("maxOutputTokens", 0)};
  };
  providers_->add(std::make_unique<infra::providers::HttpModelProvider>(
      *httpClient_, infra::providers::makeAnthropicAdapter(), endpoint("anthropic", "Anthropic")));
  providers_->add(std::make_unique<infra::providers::HttpModelProvider>(
      *httpClient_, infra::providers::makeOpenAiAdapter(), endpoint("openai", "OpenAI-compatible")));
  providers_->add(std::make_unique<infra::providers::HttpModelProvider>(
      *httpClient_, infra::providers::makeOllamaAdapter(), endpoint("ollama", "Ollama")));
  std::unique_ptr<core::providers::MockProvider> mock;
  if (const std::string scenario = cfg["mock"].value("scenario", ""); !scenario.empty()) {
    try {
      mock = std::make_unique<core::providers::MockProvider>(core::providers::MockProvider::fromFile(scenario));
    } catch (const std::exception& e) {
      logger_->warn("mock scenario ignored: {}", e.what());
    }
  }
  providers_->add(mock ? std::move(mock) : std::make_unique<core::providers::MockProvider>());

  // Tools (spec M4). The sandbox is probed on first use (it starts a process); without it process.run is refused unless
  // the user allowed unsandboxed execution.
  sandbox_ = infra::sandbox::makePlatformSandbox();
  unconfined_ = infra::sandbox::makeUnconfined();
  tools_ = std::make_unique<core::tools::ToolRegistry>();
  infra::tools::registerBuiltinTools(
      *tools_,
      {sandbox_.get(), unconfined_.get(), [flag = &allowUnsandboxed_] { return flag->load(); }, httpClient_.get()});
  // Skills (spec 7): the library lives in <data>/skills; edits made outside the app are detected at start.
  skills_ = std::make_unique<infra::skills::SkillStore>(dataDir_ / "skills");
  for (const auto& name : skills_->verify()) {
    logger_->warn("skill {} was changed outside the app and needs approval", name);
  }
  // --safe-mode: skills stay installed but are not offered to models.
  if (!options_.safeMode) {
    infra::skills::registerSkillTools(
        *tools_,
        {skills_.get(), sandbox_.get(),
         [bus = eventBus_.get(), writer = dbWriter_.get(), clock = &clock_](
             const std::string& skill, const std::string& action, const std::string& detail) {
           core::events::ActivityEvent ev;
           ev.projectId = "global";
           ev.type = core::events::EventType::SkillUsed;
           ev.status = core::events::EventStatus::Ok;
           ev.summary = "Skill " + skill + ": " + action;
           ev.inputJson = nlohmann::json{{"skill", skill}, {"action", action}, {"detail", detail}}.dump();
           bus->publish(std::move(ev));
           core::audit::AuditEntry a;
           a.projectId = "global";
           a.timeUs = clock->wallTimeUs();
           a.actor = "assistant";
           a.action = "skill_" + action;
           a.target = skill;
           a.paramsJson = nlohmann::json{{"detail", detail}}.dump();
           a.result = "ok";
           writer->post([a = std::move(a)](infra::db::Database& db) { infra::db::AuditRepository::append(db, a); });
         },
         [projects = projects_.get()](const std::string& projectId, const std::string& skill) {
           if (projectId == "global" || projectId.empty()) {
             return true;
           }
           const auto s = projects->session(projectId);
           return s && std::find(s->info.skills.begin(), s->info.skills.end(), skill) != s->info.skills.end();
         }});
  }
  registerArtifactTool(*tools_, *projects_, *eventBus_, clock_, *ids_);
  registerOrchestratorTools(*tools_, [this](const std::string& projectId) { return agentManager(projectId); });
  toolExecutor_ = std::make_unique<core::tools::ToolExecutor>(
      *tools_, *eventBus_, clock_, auditSink(), [redactor](std::string_view text) { return redactor->redact(text); });
  McpManager::Deps mcp;
  mcp.bus = eventBus_.get();
  mcp.tools = tools_.get();
  mcp.secrets = secrets_.get();
  mcp.stateDir = dataDir_ / "mcp";
  mcp.factoryFor = [sandbox = sandbox_.get(), http = httpClient_.get()](const core::mcp::McpServerConfig& c) {
    return infra::mcp::transportFactory(c, *sandbox, *http);
  };
  mcp_ = std::make_unique<McpManager>(std::move(mcp));
  applySecurityConfig();
}

void AppContext::startMcp() {
  if (options_.safeMode) {
    logger_->info("safe mode: MCP servers are not started");
    mcp_->configure(config_->effective()["mcp"], false);
    return;
  }
  mcp_->configure(config_->effective()["mcp"], true);
}

std::function<void(core::audit::AuditEntry)> AppContext::auditSink() {
  return [writer = dbWriter_.get(), projects = projects_.get()](core::audit::AuditEntry entry) {
    // Each project's chain lives in its own project.db (spec 9.1).
    const auto project = projects->writerFor(entry.projectId);
    (project ? project.get() : writer)->post([entry = std::move(entry)](infra::db::Database& db) {
      infra::db::AuditRepository::append(db, entry);
    });
  };
}

AgentManager* AppContext::agentManager(const std::string& projectId) {
  const auto it = agents_.find(projectId);
  return it == agents_.end() ? nullptr : it->second.get();
}

std::vector<AgentManager*> AppContext::agentManagers() {
  std::vector<AgentManager*> out;
  for (auto& [id, m] : agents_) out.push_back(m.get());
  return out;
}

AgentManager& AppContext::startAgents(const ProjectSession& session, AgentManager::Snapshot snapshot) {
  stopAgents(session.info.id);
  AgentManager::Deps d;
  d.project = session.info;
  d.tools = projectToolContext(session.info);
  d.writer = session.writer;
  d.bus = eventBus_.get();
  d.clock = &clock_;
  d.ids = ids_.get();
  d.executor = toolExecutor_.get();
  d.registry = tools_.get();
  d.providerFor = [this](const std::string& model) { return agentProvider_ ? agentProvider_(model) : nullptr; };
  d.defaultModel = [this, project = session.info.defaultModel] {
    return !project.empty() ? project : agentModel_ ? agentModel_() : std::string();
  };
  d.audit = auditSink();
  d.toolFilter = projectToolFilter(session.info);
  auto m = std::make_unique<AgentManager>(std::move(d));
  m->restore(std::move(snapshot));
  auto& ref = *m;
  agents_[session.info.id] = std::move(m);
  return ref;
}

void AppContext::stopAgents(const std::string& projectId) {
  agents_.erase(projectId);
}

void AppContext::setAgentModels(std::function<core::providers::IModelProvider*(const std::string&)> providerFor,
                                std::function<std::string()> defaultModel) {
  agentProvider_ = std::move(providerFor);
  agentModel_ = std::move(defaultModel);
}

void AppContext::killSwitch() {
  logger_->warn("kill switch: stopping all tools and model requests");
  for (auto& [id, manager] : agents_) {
    manager->killProject("user");
  }
  const std::size_t tools = toolExecutor_->running();
  toolExecutor_->cancelAll();
  providers_->cancelAll();
  core::events::ActivityEvent ev;
  ev.projectId = "global";
  ev.type = core::events::EventType::KillSwitch;
  ev.status = core::events::EventStatus::Ok;
  ev.summary = "Kill switch: everything stopped";
  ev.outputJson = nlohmann::json{{"scope", "app"}, {"tools_cancelled", tools}}.dump();
  eventBus_->publish(std::move(ev));
  core::audit::AuditEntry a;
  a.projectId = "global";
  a.timeUs = clock_.wallTimeUs();
  a.actor = "user";
  a.action = "kill_switch";
  a.target = "app";
  a.paramsJson = "{}";
  a.result = "ok";
  dbWriter_->post([a = std::move(a)](infra::db::Database& db) { infra::db::AuditRepository::append(db, a); });
}

void AppContext::applyProjectPolicy(const core::projects::ProjectInfo& project) {
  projectPolicies_[project.id] = project;
  toolExecutor_->setProjectPolicy(project.id, projectPolicy(project, globalPolicy_));
}

void AppContext::applySecurityConfig() {
  const auto& sec = config_->effective()["security"];
  std::filesystem::path workspace = sec.value("workspace", "");
  if (workspace.empty()) {
    workspace = dataDir_ / "workspace";
  }
  std::error_code ec;
  std::filesystem::create_directories(workspace, ec);
  if (ec) {
    logger_->warn("workspace {} not usable: {}", workspace.string(), ec.message());
  }
  workspace = std::filesystem::weakly_canonical(workspace, ec);
  toolContext_.roots = {workspace};
  toolContext_.backupDir = dataDir_ / "backups";
  toolContext_.projectId = "global";

  core::permissions::Policy policy;
  policy.workspaceRoots = {workspace.generic_string()};
  // Installed skills may be read (skill.load, skill.read_file), never written by tools.
  policy.readRoots = {std::filesystem::weakly_canonical(skills_->root(), ec).generic_string()};
  policy.rules = core::permissions::globalRulesFromJson(sec.value("rules", nlohmann::json::array()));
  policy.trustTaintedContext = sec.value("trustTaintedContext", false);
  allowUnsandboxed_ = sec.value("allowUnsandboxedExecution", false);
  globalPolicy_ = policy;
  toolExecutor_->setPolicy(std::move(policy));
  for (const auto& [id, project] : projectPolicies_) {
    toolExecutor_->setProjectPolicy(id, projectPolicy(project, globalPolicy_));
  }
  if (mcp_) {
    // Each MCP server's working directory and the roots it is told about (spec 8.1.4).
    mcp_->setRoots({workspace.string()});
    mcp_->setWorkspace(workspace.string());
  }
}

void AppContext::saveConfigAsync() {
  const std::uint64_t seq = ++configSaveSeq_;
  QThreadPool::globalInstance()->start([store = *config_, logger = logger_, saves = configSaves_, seq] {
    const std::lock_guard lock(saves->mutex);
    if (seq < saves->written) {
      return;  // a newer snapshot is already on disk
    }
    try {
      store.save();
      saves->written = seq;
    } catch (const std::exception& e) {
      logger->error("config save failed: {}", e.what());
    }
  });
}

AppContext::~AppContext() {
  agents_.clear();        // stops agent runs before the tools and providers they use
  mcp_.reset();           // ends MCP calls, stops server processes
  toolExecutor_.reset();  // cancels running tools and waits for them
  providers_.reset();     // cancels streams
  httpClient_.reset();    // stops the network thread
  eventBus_.reset();
  projects_.reset();  // drains project writes
  dbReader_.reset();  // waits for running queries
  dbWriter_.reset();  // drains pending writes
  if (logger_) {
    logger_->info("shutdown");
    logger_->flush();
  }
}

}  // namespace od::app
