#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>

#include <nlohmann/json.hpp>
#include <spdlog/logger.h>
#include <spdlog/sinks/ostream_sink.h>

#include <gtest/gtest.h>

#include "od/infra/logging/JsonFormatter.hpp"
#include "od/infra/logging/Log.hpp"
#include "od/infra/logging/RedactingSink.hpp"

namespace lg = od::infra::logging;

TEST(RedactingSink, RedactsBeforeInnerSinkAndEmitsJson) {
  std::ostringstream out;
  auto inner = std::make_shared<spdlog::sinks::ostream_sink_st>(out);
  auto sink = std::make_shared<lg::RedactingSinkSt>(inner, std::make_shared<const lg::Redactor>());
  sink->set_formatter(std::make_unique<lg::JsonFormatter>());
  spdlog::logger logger("t", sink);

  logger.info("calling with Authorization: Bearer abcdefghijklmnop \"quoted\"");

  const auto j = nlohmann::json::parse(out.str());
  EXPECT_EQ(j["level"], "info");
  EXPECT_EQ(j["logger"], "t");
  EXPECT_EQ(j["msg"], "calling with Authorization: Bearer [REDACTED] \"quoted\"");
}

TEST(CreateLogger, WritesRedactedJsonFile) {
  const auto dir = std::filesystem::temp_directory_path() / "od_logging_test";
  std::filesystem::remove_all(dir);
  {
    lg::LogConfig cfg;
    cfg.directory = dir;
    cfg.console = false;
    cfg.knownSecrets = {"literal-secret-value"};
    auto logger = lg::createLogger("file", cfg);
    logger->info("key literal-secret-value password=hunter2");
    logger->flush();
  }
  std::string line;
  {
    std::ifstream in(dir / "orchestra-desk.log");  // closed before remove_all (Windows locks open files)
    ASSERT_TRUE(std::getline(in, line));
  }
  EXPECT_EQ(line.find("literal-secret-value"), std::string::npos);
  EXPECT_EQ(line.find("hunter2"), std::string::npos);
  EXPECT_TRUE(nlohmann::json::accept(line));
  std::filesystem::remove_all(dir);
}

TEST(ParseLevel, KnownAndUnknown) {
  EXPECT_EQ(lg::parseLevel("debug"), spdlog::level::debug);
  EXPECT_EQ(lg::parseLevel("off"), spdlog::level::off);
  EXPECT_EQ(lg::parseLevel("nonsense"), spdlog::level::info);
}
