#include "AppContext.hpp"

#include <random>

#include <QStandardPaths>

#include "od/core/BuildInfo.hpp"
#include "od/core/providers/MockProvider.hpp"
#include "od/infra/db/ActivityRepository.hpp"
#include "od/infra/db/AppSchema.hpp"
#include "od/infra/keychain/KeychainSecretStore.hpp"
#include "od/infra/logging/Log.hpp"
#include "od/infra/logging/Redactor.hpp"
#include "od/infra/providers/HttpModelProvider.hpp"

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

  auto redactor = std::make_shared<const infra::logging::Redactor>();
  eventBus_ = std::make_unique<core::events::EventBus>(
      clock_, *ids_, [redactor](std::string_view text) { return redactor->redact(text); });
  eventBus_->addSink([writer = dbWriter_.get()](const core::events::ActivityEvent& event) {
    writer->post([event](infra::db::Database& db) { infra::db::ActivityRepository::insert(db, event); });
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
}

AppContext::~AppContext() {
  providers_.reset();   // cancels streams
  httpClient_.reset();  // stops the network thread
  eventBus_.reset();
  dbReader_.reset();  // waits for running queries
  dbWriter_.reset();  // drains pending writes
  if (logger_) {
    logger_->info("shutdown");
    logger_->flush();
  }
}

}  // namespace od::app
