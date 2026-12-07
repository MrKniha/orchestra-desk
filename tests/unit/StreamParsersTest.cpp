#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "od/infra/net/StreamParsers.hpp"

using od::infra::net::NdjsonParser;
using od::infra::net::SseEvent;
using od::infra::net::SseParser;

namespace {

std::vector<SseEvent> parseInPieces(const std::string& input, std::size_t piece) {
  SseParser p;
  std::vector<SseEvent> out;
  for (std::size_t i = 0; i < input.size(); i += piece) {
    p.feed(std::string_view(input).substr(i, piece), [&](SseEvent&& e) { out.push_back(std::move(e)); });
  }
  return out;
}

}  // namespace

TEST(SseParser, ParsesEveryFragmentation) {
  const std::string input =
      "\xEF\xBB\xBF: comment\r\n"
      "event: message_start\r\n"
      "data: {\"a\":1}\r\n"
      "\r\n"
      "data: line1\n"
      "data: line2\n"
      "id: 7\n"
      "retry: 1500\n"
      "\n"
      "data:no-space\r"
      "\r"
      "event: ignored-without-data\n"
      "\n"
      "data: unterminated";
  for (std::size_t piece = 1; piece <= input.size(); ++piece) {
    const auto events = parseInPieces(input, piece);
    ASSERT_EQ(events.size(), 3U) << "piece " << piece;
    EXPECT_EQ(events[0].event, "message_start");
    EXPECT_EQ(events[0].data, "{\"a\":1}");
    EXPECT_EQ(events[1].event, "message");
    EXPECT_EQ(events[1].data, "line1\nline2");
    EXPECT_EQ(events[1].id, "7");
    EXPECT_EQ(events[1].retryMs, 1500);
    EXPECT_EQ(events[2].data, "no-space");
    EXPECT_EQ(events[2].id, "7");  // last event id persists
  }
}

TEST(SseParser, KeepsNonBomPrefixAndEmptyData) {
  SseParser p;
  std::vector<SseEvent> out;
  const auto sink = [&](SseEvent&& e) { out.push_back(std::move(e)); };
  p.feed("\xEF", sink);
  p.feed("X\n\ndata\n\ndata:\ndata:\n\n", sink);  // "data" with no colon = empty value
  ASSERT_EQ(out.size(), 2U);
  EXPECT_EQ(out[0].data, "");
  EXPECT_EQ(out[1].data, "\n");
}

TEST(SseParser, DropsOversizedEventAndRecovers) {
  SseParser p(64);
  std::vector<SseEvent> out;
  const auto sink = [&](SseEvent&& e) { out.push_back(std::move(e)); };
  p.feed("data: " + std::string(200, 'x') + "\n\ndata: ok\n\n", sink);
  EXPECT_TRUE(p.overflowed());
  ASSERT_EQ(out.size(), 1U);
  EXPECT_EQ(out[0].data, "ok");
}

TEST(NdjsonParser, HandlesFragmentsBlankAndInvalidLines) {
  const std::string input = "{\"a\":1}\r\n\n  \nnot json\n{\"b\":\n2}\n{\"c\":3}";
  for (std::size_t piece = 1; piece <= input.size(); ++piece) {
    NdjsonParser p;
    std::vector<nlohmann::json> values;
    std::vector<std::string> errors;
    const auto onValue = [&](nlohmann::json&& j) { values.push_back(std::move(j)); };
    const auto onError = [&](const std::string& e) { errors.push_back(e); };
    for (std::size_t i = 0; i < input.size(); i += piece) {
      p.feed(std::string_view(input).substr(i, piece), onValue, onError);
    }
    p.finish(onValue, onError);
    ASSERT_EQ(values.size(), 2U) << "piece " << piece;
    EXPECT_EQ(values[0]["a"], 1);
    EXPECT_EQ(values[1]["c"], 3);
    EXPECT_EQ(errors.size(), 3U);  // "not json", "{\"b\":", "2}"
  }
}

TEST(NdjsonParser, ReportsOversizedLineOnce) {
  NdjsonParser p(16);
  std::vector<nlohmann::json> values;
  int errors = 0;
  const auto onValue = [&](nlohmann::json&& j) { values.push_back(std::move(j)); };
  const auto onError = [&](const std::string&) { ++errors; };
  p.feed(std::string(10, ' '), onValue, onError);
  p.feed(std::string(10, ' ') + "\n{\"ok\":true}\n", onValue, onError);
  EXPECT_EQ(errors, 1);
  ASSERT_EQ(values.size(), 1U);
}
