#include <gtest/gtest.h>

#include "od/core/providers/Context.hpp"
#include "od/core/providers/Retry.hpp"

using namespace od::core::providers;
using namespace std::chrono_literals;
using od::core::chat::Role;

TEST(RetryPolicy, BacksOffWithinBoundsAndGivesUp) {
  RetryPolicy p;
  p.maxAttempts = 4;
  p.baseDelay = 100ms;
  p.maxDelay = 1000ms;
  EXPECT_EQ(p.nextDelay(1, true, false, std::nullopt, 0.0), 10ms);
  EXPECT_EQ(p.nextDelay(1, true, false, std::nullopt, 1.0), 100ms);
  EXPECT_EQ(p.nextDelay(3, true, false, std::nullopt, 1.0), 400ms);
  EXPECT_EQ(p.nextDelay(4, true, false, std::nullopt, 1.0), std::nullopt);  // attempts exhausted
  RetryPolicy big = p;
  big.maxAttempts = 20;
  EXPECT_EQ(big.nextDelay(10, true, false, std::nullopt, 1.0), 1000ms);  // capped
  EXPECT_EQ(p.nextDelay(1, false, false, std::nullopt, 0.5), std::nullopt);
  EXPECT_EQ(p.nextDelay(1, true, true, std::nullopt, 0.5), std::nullopt);  // output already delivered
  EXPECT_EQ(p.nextDelay(1, true, false, 7000ms, 0.5), 7000ms);             // Retry-After wins
}

TEST(RetryPolicy, RetryableStatuses) {
  for (const int s : {408, 409, 429, 500, 502, 503, 529}) {
    EXPECT_TRUE(RetryPolicy::isRetryableStatus(s)) << s;
  }
  for (const int s : {200, 400, 401, 403, 404, 413}) {
    EXPECT_FALSE(RetryPolicy::isRetryableStatus(s)) << s;
  }
}

TEST(RetryAfter, ParsesSecondsAndHttpDate) {
  EXPECT_EQ(parseRetryAfter(" 3 ", 0), 3000ms);
  EXPECT_EQ(parseRetryAfter("0.5", 0), 500ms);
  EXPECT_EQ(parseRetryAfter("Wed, 21 Oct 2015 07:28:10 GMT", 1445412480), 10000ms);
  EXPECT_EQ(parseRetryAfter("Wed, 21 Oct 2015 07:28:00 GMT", 1445412490), 0ms);  // in the past
  EXPECT_EQ(parseRetryAfter("soon", 0), std::nullopt);
  EXPECT_EQ(parseRetryAfter("-1", 0), std::nullopt);
  EXPECT_EQ(parseRetryAfter("", 0), std::nullopt);
}

namespace {

ChatMessage msg(Role r, std::size_t chars) {
  ChatMessage m;
  m.role = r;
  m.content.push_back(ContentBlock::textBlock(std::string(chars, 'x')));
  return m;
}

}  // namespace

TEST(ContextFit, KeepsEverythingWhenItFits) {
  const auto r = fitToContext({msg(Role::User, 40), msg(Role::Assistant, 40)}, "sys", 1000);
  EXPECT_EQ(r.droppedMessages, 0U);
  EXPECT_EQ(r.messages.size(), 2U);
}

TEST(ContextFit, DropsOldestAndStartsWithUser) {
  std::vector<ChatMessage> history;
  for (int i = 0; i < 10; ++i) {
    history.push_back(msg(i % 2 == 0 ? Role::User : Role::Assistant, 400));  // ~104 tokens each
  }
  const auto r = fitToContext(history, "", 350);
  EXPECT_GT(r.droppedMessages, 0U);
  ASSERT_FALSE(r.messages.empty());
  EXPECT_EQ(r.messages.front().role, Role::User);
  EXPECT_LE(r.estimatedTokens, 350U);
  EXPECT_EQ(r.droppedMessages + r.messages.size(), 10U);
}

TEST(ContextFit, AlwaysKeepsLastMessage) {
  const auto r = fitToContext({msg(Role::User, 4000), msg(Role::User, 4000)}, "", 10);
  ASSERT_EQ(r.messages.size(), 1U);
  EXPECT_EQ(r.droppedMessages, 1U);
}

#include "od/core/config/ConfigStore.hpp"

TEST(ProviderConfig, DefaultsValidateAndBadEndpointsAreRejected) {
  EXPECT_TRUE(od::core::config::ConfigStore::validate(od::core::config::ConfigStore::defaults()).empty());
  const auto& providers = od::core::config::ConfigStore::defaults()["providers"];
  EXPECT_EQ(providers["active"], "anthropic");
  EXPECT_EQ(providers["anthropic"]["model"], "claude-opus-5-5");
  auto doc = od::core::config::ConfigStore::defaults();
  doc["providers"]["openai"]["baseUrl"] = "ftp://example.com";
  EXPECT_FALSE(od::core::config::ConfigStore::validate(doc).empty());
  doc = od::core::config::ConfigStore::defaults();
  doc["providers"]["anthropic"]["apiKey"] = "sk-ant-never-here";  // keys never live in config
  EXPECT_FALSE(od::core::config::ConfigStore::validate(doc).empty());
}
