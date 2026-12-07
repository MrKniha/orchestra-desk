#include <filesystem>
#include <fstream>

#include <gtest/gtest.h>

#include "od/core/config/ConfigStore.hpp"
#include "od/core/config/SecretStore.hpp"
#include "od/core/util/AtomicFile.hpp"

using nlohmann::json;
using od::core::config::ConfigStore;

namespace {

std::filesystem::path freshDir(const char* name) {
  auto dir = std::filesystem::temp_directory_path() / name;
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);
  return dir;
}

void writeText(const std::filesystem::path& p, const std::string& text) {
  std::ofstream(p) << text;
}

}  // namespace

TEST(ConfigStore, DefaultsAreValidAgainstSchema) {
  EXPECT_TRUE(ConfigStore::validate(ConfigStore::defaults()).empty());
  EXPECT_EQ(ConfigStore::defaults()["version"], ConfigStore::kCurrentVersion);
  EXPECT_FALSE(ConfigStore::defaults()["telemetry"]["enabled"].get<bool>());  // opt-in only
}

TEST(ConfigStore, MissingFileGivesDefaults) {
  ConfigStore store(freshDir("od_cfg_missing") / "config.json");
  EXPECT_TRUE(store.load().empty());
  EXPECT_EQ(store.get<int>("/limits/maxAgents"), 8);
  EXPECT_EQ(store.get<std::string>("/logging/level"), "info");
}

TEST(ConfigStore, FileLayerOverridesDefaults) {
  const auto dir = freshDir("od_cfg_file");
  writeText(dir / "config.json", R"({"version":1,"limits":{"maxAgents":3}})");
  ConfigStore store(dir / "config.json");
  EXPECT_TRUE(store.load().empty());
  EXPECT_EQ(store.get<int>("/limits/maxAgents"), 3);
  EXPECT_EQ(store.get<int>("/limits/maxParallelTasks"), 4);
}

TEST(ConfigStore, InvalidFileIsIgnoredWithReadableErrors) {
  const auto dir = freshDir("od_cfg_invalid");
  writeText(dir / "config.json", R"({"version":1,"limits":{"maxAgents":0},"apiKey":"sk-x"})");
  ConfigStore store(dir / "config.json");
  const auto problems = store.load();
  ASSERT_GE(problems.size(), 2U);
  EXPECT_NE(problems[0].find("invalid"), std::string::npos);
  EXPECT_EQ(store.get<int>("/limits/maxAgents"), 8);
  EXPECT_FALSE(store.effective().contains("apiKey"));
}

TEST(ConfigStore, UnparsableFileIsReported) {
  const auto dir = freshDir("od_cfg_garbage");
  writeText(dir / "config.json", "{not json");
  ConfigStore store(dir / "config.json");
  EXPECT_EQ(store.load().size(), 1U);
  EXPECT_EQ(store.get<int>("/limits/maxAgents"), 8);
}

TEST(ConfigStore, MigratesVersionlessFile) {
  const auto doc = ConfigStore::migrate(json::parse(R"({"general":{"theme":"dark","language":"en"}})"));
  EXPECT_EQ(doc["version"], 1);
  EXPECT_EQ(doc["appearance"]["theme"], "dark");
  EXPECT_FALSE(doc["general"].contains("theme"));
  EXPECT_THROW((void)ConfigStore::migrate(json::parse(R"({"version":99})")), std::invalid_argument);
}

TEST(ConfigStore, EnvNameMapping) {
  const auto o = ConfigStore::envOverrides(
      {{"ORCHESTRA_LIMITS__MAX_AGENTS", "12"}, {"ORCHESTRA_LOGGING__LEVEL", "debug"}, {"PATH", "/bin"}});
  ASSERT_EQ(o.size(), 2U);
  EXPECT_EQ(o[0].first, "/limits/maxAgents");
  EXPECT_EQ(o[0].second, 12);
  EXPECT_EQ(o[1].first, "/logging/level");
  EXPECT_EQ(o[1].second, "debug");
}

TEST(ConfigStore, LayerPrecedenceAndInvalidOverridesSkipped) {
  const auto dir = freshDir("od_cfg_layers");
  writeText(dir / "config.json", R"({"version":1,"logging":{"level":"warn"},"limits":{"maxAgents":3}})");
  ConfigStore store(dir / "config.json");
  const auto problems = store.load({{"ORCHESTRA_LOGGING__LEVEL", "debug"},
                                    {"ORCHESTRA_LIMITS__MAX_AGENTS", "0"},  // invalid: below minimum
                                    {"ORCHESTRA_NOPE__KEY", "1"}},          // unknown key
                                   json{{"logging", {{"level", "trace"}}}});
  EXPECT_EQ(problems.size(), 2U);
  EXPECT_EQ(store.get<std::string>("/logging/level"), "trace");  // CLI > env > file
  EXPECT_EQ(store.get<int>("/limits/maxAgents"), 3);             // invalid env skipped
  EXPECT_EQ(store.fileLayer()["logging"]["level"], "warn");      // overrides never leak into the file
}

TEST(ConfigStore, SetValidatesAndSaveRoundTrips) {
  const auto dir = freshDir("od_cfg_save");
  {
    ConfigStore store(dir / "config.json");
    store.load();
    EXPECT_FALSE(store.set("/appearance/theme", "neon").empty());
    EXPECT_FALSE(store.set("/secrets/apiKey", "sk-x").empty());
    EXPECT_TRUE(store.set("/appearance/theme", "dark").empty());
    store.save();
  }
  ConfigStore reloaded(dir / "config.json");
  EXPECT_TRUE(reloaded.load().empty());
  EXPECT_EQ(reloaded.get<std::string>("/appearance/theme"), "dark");
  EXPECT_EQ(reloaded.fileLayer()["version"], 1);
  for (const auto& entry : std::filesystem::directory_iterator(dir)) {
    EXPECT_EQ(entry.path().filename(), "config.json");  // no temp files left behind
  }
}

TEST(AtomicFile, ReplacesExistingAndReportsMissing) {
  const auto dir = freshDir("od_atomic");
  od::core::util::writeFileAtomic(dir / "sub" / "f.txt", "one");
  od::core::util::writeFileAtomic(dir / "sub" / "f.txt", "two");
  EXPECT_EQ(od::core::util::readFile(dir / "sub" / "f.txt"), "two");
  EXPECT_FALSE(od::core::util::readFile(dir / "missing.txt").has_value());
}

TEST(SecretStore, InMemoryRoundTrip) {
  od::core::config::InMemorySecretStore store;
  const auto key = od::core::config::secretKey("provider", "anthropic", "api_key");
  EXPECT_EQ(key, "provider/anthropic/api_key");
  store.write(key, "sk-secret", [](const std::string& err) { EXPECT_TRUE(err.empty()); });
  std::optional<std::string> got;
  store.read(key, [&](std::optional<std::string> v, const std::string&) { got = std::move(v); });
  EXPECT_EQ(got, "sk-secret");
  store.remove(key, [](const std::string&) {});
  store.read(key, [&](std::optional<std::string> v, const std::string&) { got = std::move(v); });
  EXPECT_FALSE(got.has_value());
}
