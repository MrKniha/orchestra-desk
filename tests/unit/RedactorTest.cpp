#include <gtest/gtest.h>

#include "od/infra/logging/Redactor.hpp"

using od::infra::logging::Redactor;

namespace {

void expectClean(const std::string& out, const std::string& secret) {
  EXPECT_EQ(out.find(secret), std::string::npos) << out;
  EXPECT_NE(out.find(Redactor::kMask), std::string::npos) << out;
}

}  // namespace

TEST(Redactor, AnthropicAndOpenAiKeys) {
  const Redactor r;
  expectClean(r.redact("key sk-ant-api03-AbCdEfGhIjKlMnOpQrStUv end"), "AbCdEfGhIjKlMnOpQrStUv");
  expectClean(r.redact("sk-proj-1234567890abcdefghij"), "1234567890abcdefghij");
}

TEST(Redactor, AuthorizationHeaderKeepsScheme) {
  const Redactor r;
  const auto out = r.redact("Authorization: Bearer eyJhbGciOi.payload.sig");
  EXPECT_EQ(out, "Authorization: Bearer [REDACTED]");
  EXPECT_EQ(r.redact("authorization=abc123secret"), "authorization=[REDACTED]");
}

TEST(Redactor, JsonKeyValues) {
  const Redactor r;
  const auto out = r.redact(R"({"api_key":"abc","password": "hunter2","x-api-key":"zzz","model":"m"})");
  EXPECT_EQ(out, R"({"api_key":"[REDACTED]","password": "[REDACTED]","x-api-key":"[REDACTED]","model":"m"})");
}

TEST(Redactor, QueryStringToken) {
  const Redactor r;
  EXPECT_EQ(r.redact("https://h/x?token=abc&x=1"), "https://h/x?token=[REDACTED]&x=1");
}

TEST(Redactor, DoesNotTouchOrdinaryText) {
  const Redactor r;
  const std::string text = "max_tokens: 1024, tokens used 55, skill sk-short";
  EXPECT_EQ(r.redact(text), text);
}

TEST(Redactor, KnownLiteralSecrets) {
  const Redactor r({"my-very-own-secret", "", "own"});
  const auto out = r.redact("value=my-very-own-secret and own");
  EXPECT_EQ(out, "value=[REDACTED] and [REDACTED]");
}

TEST(Redactor, GithubAndAwsTokens) {
  const Redactor r;
  expectClean(r.redact("ghp_ABCDEFGHIJKLMNOPQRSTUVWXYZ0123"), "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123");
  expectClean(r.redact("AKIAABCDEFGHIJKLMNOP"), "AKIAABCDEFGHIJKLMNOP");
}

TEST(Redactor, Idempotent) {
  const Redactor r;
  const auto once = r.redact("Authorization: Bearer abcdefghijkl token=xyz");
  EXPECT_EQ(r.redact(once), once);
}

// The keyword prefilter (M10) is case-insensitive like the rules, and text without keywords is left alone.
TEST(Redactor, PrefilterKeepsCaseInsensitiveMatches) {
  const Redactor r;
  EXPECT_EQ(r.redact("TOKEN=abcdef123"), "TOKEN=[REDACTED]");
  EXPECT_EQ(r.redact("Authorization: Bearer abcdefghijkl"), "Authorization: Bearer [REDACTED]");
  EXPECT_EQ(r.redact("x akiaIOSFODNN7EXAMPLE"), "x akiaIOSFODNN7EXAMPLE");  // AWS ids are upper case only
  EXPECT_EQ(r.redact("fs.read file-12.txt"), "fs.read file-12.txt");
}
