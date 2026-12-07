#include <filesystem>

#include <gtest/gtest.h>

#include "od/infra/db/ActivityRepository.hpp"

#include "AppContext.hpp"

namespace {

od::app::AppOptions testOptions(const std::filesystem::path& base) {
  od::app::AppOptions opt;
  opt.dataDir = base;
  opt.profile = "qa";
  opt.consoleLog = false;
  opt.useOsKeychain = false;
  opt.env = {};
  return opt;
}

}  // namespace

TEST(AppContext, CreatesLogDirectoryUnderProfile) {
  const auto base = std::filesystem::temp_directory_path() / "od_appcontext_test";
  std::filesystem::remove_all(base);
  {
    const od::app::AppContext ctx(testOptions(base));
    EXPECT_EQ(ctx.dataDir(), base / "profiles" / "qa");
    ASSERT_TRUE(ctx.logger());
    EXPECT_TRUE(std::filesystem::is_directory(ctx.logDir()));
    EXPECT_TRUE(ctx.configProblems().empty());
  }
  EXPECT_TRUE(std::filesystem::exists(base / "profiles" / "qa" / "logs" / "orchestra-desk.log"));
  std::filesystem::remove_all(base);
}

TEST(AppContext, PublishedEventsArePersistedRedacted) {
  const auto base = std::filesystem::temp_directory_path() / "od_appcontext_events";
  std::filesystem::remove_all(base);
  std::filesystem::path dbPath;
  {
    od::app::AppContext ctx(testOptions(base));
    dbPath = ctx.appDbPath();
    od::core::events::ActivityEvent e;
    e.projectId = "global";
    e.type = od::core::events::EventType::Message;
    e.summary = "Authorization: Bearer abcdefghijklmnop";
    ctx.eventBus().publish(e);
    ctx.dbWriter().flush();
  }
  {
    auto db = od::infra::db::Database::open(dbPath, {.readOnly = true});
    const auto page = od::infra::db::ActivityRepository::page(db, {.projectId = "global"});
    ASSERT_EQ(page.size(), 1U);
    EXPECT_EQ(page[0].summary, "Authorization: Bearer [REDACTED]");
  }  // closed before remove_all (Windows locks open files)
  std::filesystem::remove_all(base);
}

TEST(AppContext, CliLogLevelBeatsEnvironment) {
  const auto base = std::filesystem::temp_directory_path() / "od_appcontext_cli";
  std::filesystem::remove_all(base);
  auto opt = testOptions(base);
  opt.env = {{"ORCHESTRA_LOGGING__LEVEL", "error"}};
  opt.logLevel = "debug";
  od::app::AppContext ctx(opt);
  EXPECT_EQ(ctx.config().get<std::string>("/logging/level"), "debug");
  EXPECT_EQ(ctx.logger()->level(), spdlog::level::debug);
}
