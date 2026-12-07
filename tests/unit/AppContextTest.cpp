#include <filesystem>

#include <gtest/gtest.h>

#include "AppContext.hpp"

TEST(AppContext, CreatesLogDirectoryUnderProfile) {
  const auto base = std::filesystem::temp_directory_path() / "od_appcontext_test";
  std::filesystem::remove_all(base);
  {
    od::app::AppOptions opt;
    opt.dataDir = base;
    opt.profile = "qa";
    opt.consoleLog = false;
    const od::app::AppContext ctx(opt);
    EXPECT_EQ(ctx.dataDir(), base / "profiles" / "qa");
    ASSERT_TRUE(ctx.logger());
    EXPECT_TRUE(std::filesystem::is_directory(ctx.logDir()));
  }
  EXPECT_TRUE(std::filesystem::exists(base / "profiles" / "qa" / "logs" / "orchestra-desk.log"));
  std::filesystem::remove_all(base);
}
