#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "od/infra/providers/Adapters.hpp"

using namespace od::infra::providers;
using od::core::chat::Role;
using od::core::providers::ChatMessage;
using od::core::providers::ContentBlock;
using Kind = StreamEvent::Kind;
using json = nlohmann::json;

namespace {

std::vector<StreamEvent> decodeBytewise(const ProtocolAdapter& a, const std::string& wire) {
  auto d = a.decoder();
  std::vector<StreamEvent> out;
  for (const char c : wire) {
    d->feed(std::string_view(&c, 1), out);
  }
  d->finish(out);
  return out;
}

std::string text(const std::vector<StreamEvent>& events) {
  std::string t;
  for (const auto& e : events) {
    if (e.kind == Kind::TextDelta) {
      t += e.text;
    }
  }
  return t;
}

const StreamEvent* find(const std::vector<StreamEvent>& events, Kind k) {
  for (const auto& e : events) {
    if (e.kind == k) {
      return &e;
    }
  }
  return nullptr;
}

std::string header(const od::infra::net::HttpRequest& r, const char* name) {
  for (const auto& [k, v] : r.headers) {
    if (k == name) {
      return v.toStdString();
    }
  }
  return {};
}

ModelRequest sampleRequest() {
  ModelRequest r;
  r.system = "Be brief.";
  ChatMessage u;
  u.role = Role::User;
  u.content.push_back(ContentBlock::textBlock("Ahoj"));
  ChatMessage a;
  a.role = Role::Assistant;
  ContentBlock call;
  call.kind = ContentBlock::Kind::ToolUse;
  call.toolUseId = "t1";
  call.toolName = "fs_read";
  call.input = {{"path", "a.txt"}};
  a.content.push_back(call);
  ChatMessage res;
  res.role = Role::Tool;
  ContentBlock result;
  result.kind = ContentBlock::Kind::ToolResult;
  result.toolUseId = "t1";
  result.text = "obsah";
  res.content.push_back(result);
  r.messages = {u, a, res};
  r.tools.push_back({"fs_read", "Read a file", {{"type", "object"}}});
  return r;
}

const std::string kAnthropicStream =
    "event: message_start\n"
    "data: {\"type\":\"message_start\",\"message\":{\"id\":\"m\",\"model\":\"claude-opus-5-5\",\"usage\":"
    "{\"input_tokens\":12,\"output_tokens\":1}}}\n\n"
    "event: content_block_start\n"
    "data: "
    "{\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"thinking\",\"thinking\":\"\"}}\n\n"
    "event: content_block_delta\n"
    "data: "
    "{\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"thinking_delta\",\"thinking\":\"SECRET\"}}\n\n"
    "event: content_block_stop\n"
    "data: {\"type\":\"content_block_stop\",\"index\":0}\n\n"
    "event: ping\ndata: {\"type\":\"ping\"}\n\n"
    "event: content_block_start\n"
    "data: {\"type\":\"content_block_start\",\"index\":1,\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n"
    "event: content_block_delta\n"
    "data: {\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"text_delta\",\"text\":\"Dobrý \"}}\n\n"
    "event: content_block_delta\n"
    "data: {\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"text_delta\",\"text\":\"deň\"}}\n\n"
    "event: content_block_stop\ndata: {\"type\":\"content_block_stop\",\"index\":1}\n\n"
    "event: content_block_start\n"
    "data: {\"type\":\"content_block_start\",\"index\":2,\"content_block\":{\"type\":\"tool_use\",\"id\":\"toolu_1\","
    "\"name\":\"fs_read\",\"input\":{}}}\n\n"
    "event: content_block_delta\n"
    "data: {\"type\":\"content_block_delta\",\"index\":2,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":"
    "\"{\\\"path\\\":\"}}\n\n"
    "event: content_block_delta\n"
    "data: {\"type\":\"content_block_delta\",\"index\":2,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":"
    "\"\\\"a.txt\\\"}\"}}\n\n"
    "event: content_block_stop\ndata: {\"type\":\"content_block_stop\",\"index\":2}\n\n"
    "event: message_delta\n"
    "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"tool_use\"},\"usage\":{\"output_tokens\":42}}\n\n"
    "event: message_stop\ndata: {\"type\":\"message_stop\"}\n\n";

}  // namespace

TEST(AnthropicAdapter, BuildsRequestWithoutSamplingParams) {
  const auto a = makeAnthropicAdapter();
  ProviderSettings s{"anthropic", "Anthropic", "https://api.anthropic.com/", "claude-opus-5-5", 0};
  const auto req = a->streamRequest(sampleRequest(), s, "sk-ant-test");
  EXPECT_EQ(req.url.toString().toStdString(), "https://api.anthropic.com/v1/messages");
  EXPECT_EQ(header(req, "anthropic-version"), "2026-10-21");
  EXPECT_EQ(header(req, "x-api-key"), "sk-ant-test");
  const auto j = json::parse(req.body.toStdString());
  EXPECT_EQ(j["model"], "claude-opus-5-5");
  EXPECT_EQ(j["max_tokens"], 64000);
  EXPECT_TRUE(j["stream"].get<bool>());
  EXPECT_EQ(j["system"], "Be brief.");
  EXPECT_FALSE(j.contains("temperature"));
  EXPECT_FALSE(j.contains("thinking"));
  ASSERT_EQ(j["messages"].size(), 3U);
  EXPECT_EQ(j["messages"][1]["content"][0]["type"], "tool_use");
  EXPECT_EQ(j["messages"][2]["role"], "user");
  EXPECT_EQ(j["messages"][2]["content"][0]["type"], "tool_result");
  EXPECT_EQ(j["tools"][0]["input_schema"]["type"], "object");
}

TEST(AnthropicAdapter, DecodesStreamByteByByteAndDropsThinking) {
  const auto a = makeAnthropicAdapter();
  const auto events = decodeBytewise(*a, kAnthropicStream);
  EXPECT_EQ(text(events), "Dobrý deň");
  ASSERT_NE(find(events, Kind::MessageStart), nullptr);
  EXPECT_EQ(find(events, Kind::MessageStart)->model, "claude-opus-5-5");
  const auto* reasoning = find(events, Kind::Reasoning);
  ASSERT_NE(reasoning, nullptr);
  EXPECT_TRUE(reasoning->text.empty());
  for (const auto& e : events) {
    EXPECT_EQ(e.text.find("SECRET"), std::string::npos);
  }
  const auto* tool = find(events, Kind::ToolUseEnd);
  ASSERT_NE(tool, nullptr);
  EXPECT_EQ(tool->toolId, "toolu_1");
  EXPECT_EQ(tool->input["path"], "a.txt");
  ASSERT_NE(find(events, Kind::Usage), nullptr);
  EXPECT_EQ(find(events, Kind::Usage)->usage.inputTokens, 12);
  EXPECT_EQ(find(events, Kind::Usage)->usage.outputTokens, 42);
  ASSERT_EQ(events.back().kind, Kind::MessageEnd);
  EXPECT_EQ(events.back().stopReason, "tool_use");
}

TEST(AnthropicAdapter, TruncatedStreamIsRetryableProtocolError) {
  const auto a = makeAnthropicAdapter();
  const auto events = decodeBytewise(*a, kAnthropicStream.substr(0, kAnthropicStream.size() / 2));
  ASSERT_EQ(events.back().kind, Kind::Error);
  EXPECT_EQ(events.back().errorCode, "protocol");
  EXPECT_TRUE(events.back().retryable);
}

TEST(AnthropicAdapter, MapsInStreamErrors) {
  const auto a = makeAnthropicAdapter();
  const auto events = decodeBytewise(
      *a,
      "event: error\ndata: {\"type\":\"error\",\"error\":{\"type\":\"overloaded_error\",\"message\":\"busy\"}}\n\n");
  ASSERT_EQ(events.size(), 1U);
  EXPECT_EQ(events[0].errorCode, "overloaded");
  EXPECT_TRUE(events[0].retryable);
  EXPECT_EQ(events[0].text, "busy");
}

TEST(AnthropicAdapter, ParsesModels) {
  const auto a = makeAnthropicAdapter();
  const auto models = a->parseModels(
      R"({"data":[{"id":"claude-opus-5-5","display_name":"Claude Opus 5.5","max_input_tokens":1000000}],"has_more":false})");
  ASSERT_EQ(models.size(), 1U);
  EXPECT_EQ(models[0].displayName, "Claude Opus 5.5");
  EXPECT_EQ(models[0].contextTokens, 1000000);
  EXPECT_THROW((void)a->parseModels("nope"), std::exception);
}

TEST(OpenAiAdapter, BuildsRequestAndDecodesToolCalls) {
  const auto a = makeOpenAiAdapter();
  ProviderSettings s{"openai", "OpenAI", "", "gpt-test", 0};
  const auto req = a->streamRequest(sampleRequest(), s, "sk-test");
  EXPECT_EQ(req.url.toString().toStdString(), "https://api.openai.com/v1/chat/completions");
  EXPECT_EQ(header(req, "authorization"), "Bearer sk-test");
  const auto j = json::parse(req.body.toStdString());
  EXPECT_EQ(j["messages"][0]["role"], "system");
  EXPECT_EQ(j["messages"][2]["tool_calls"][0]["function"]["name"], "fs_read");
  EXPECT_EQ(j["messages"][3]["role"], "tool");
  EXPECT_EQ(j["tools"][0]["function"]["parameters"]["type"], "object");

  const std::string wire =
      "data: {\"model\":\"gpt-test\",\"choices\":[{\"delta\":{\"role\":\"assistant\",\"content\":\"Hi\"}}]}\n\n"
      "data: {\"choices\":[{\"delta\":{\"reasoning_content\":\"hidden\"}}]}\n\n"
      "data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"c1\",\"function\":{\"name\":\"fs_read\","
      "\"arguments\":\"{\\\"pa\"}}]}}]}\n\n"
      "data: "
      "{\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"function\":{\"arguments\":\"th\\\":1}\"}}]}}]}\n\n"
      "data: {\"choices\":[{\"delta\":{},\"finish_reason\":\"tool_calls\"}]}\n\n"
      "data: {\"choices\":[],\"usage\":{\"prompt_tokens\":5,\"completion_tokens\":7}}\n\n"
      "data: [DONE]\n\n";
  const auto events = decodeBytewise(*a, wire);
  EXPECT_EQ(text(events), "Hi");
  ASSERT_NE(find(events, Kind::Reasoning), nullptr);
  EXPECT_TRUE(find(events, Kind::Reasoning)->text.empty());
  ASSERT_NE(find(events, Kind::ToolUseEnd), nullptr);
  EXPECT_EQ(find(events, Kind::ToolUseEnd)->input["path"], 1);
  EXPECT_EQ(find(events, Kind::Usage)->usage.outputTokens, 7);
  EXPECT_EQ(events.back().kind, Kind::MessageEnd);
  EXPECT_EQ(events.back().stopReason, "tool_use");
}

TEST(OpenAiAdapter, LocalServerWithoutKeySendsNoAuthorization) {
  const auto a = makeOpenAiAdapter();
  ProviderSettings s{"openai", "LM Studio", "http://localhost:1234/v1", "local", 0};
  const auto req = a->streamRequest(sampleRequest(), s, "");
  EXPECT_TRUE(header(req, "authorization").empty());
  EXPECT_EQ(req.url.toString().toStdString(), "http://localhost:1234/v1/chat/completions");
}

TEST(OllamaAdapter, DecodesNdjson) {
  const auto a = makeOllamaAdapter();
  ProviderSettings s{"ollama", "Ollama", "", "llama3.2", 512};
  const auto req = a->streamRequest(sampleRequest(), s, "");
  EXPECT_EQ(req.url.toString().toStdString(), "http://localhost:11434/api/chat");
  EXPECT_EQ(json::parse(req.body.toStdString())["options"]["num_predict"], 512);

  const std::string wire =
      "{\"model\":\"llama3.2\",\"message\":{\"role\":\"assistant\",\"content\":\"Ahoj\"},\"done\":false}\n"
      "{\"model\":\"llama3.2\",\"message\":{\"role\":\"assistant\",\"content\":\"\",\"thinking\":\"x\"},\"done\":false}"
      "\n"
      "{\"model\":\"llama3.2\",\"message\":{\"role\":\"assistant\",\"content\":\" svet\"},\"done\":false}\n"
      "{\"model\":\"llama3.2\",\"message\":{\"role\":\"assistant\",\"content\":\"\"},\"done\":true,"
      "\"done_reason\":\"stop\",\"prompt_eval_count\":3,\"eval_count\":4}\n";
  const auto events = decodeBytewise(*a, wire);
  EXPECT_EQ(text(events), "Ahoj svet");
  ASSERT_NE(find(events, Kind::Reasoning), nullptr);
  EXPECT_EQ(find(events, Kind::Usage)->usage.inputTokens, 3);
  EXPECT_EQ(events.back().kind, Kind::MessageEnd);
  EXPECT_EQ(events.back().stopReason, "end_turn");

  const auto failed = decodeBytewise(*a, "{\"error\":\"model not found\"}\n");
  ASSERT_EQ(failed.back().kind, Kind::Error);
  EXPECT_EQ(failed.back().text, "model not found");
}

TEST(ErrorFromHttp, MapsStatusAndMessage) {
  const auto e = errorFromHttp(429, R"({"type":"error","error":{"type":"rate_limit_error","message":"slow down"}})");
  EXPECT_EQ(e.errorCode, "rate_limit");
  EXPECT_EQ(e.text, "slow down");
  EXPECT_TRUE(e.retryable);
  const auto auth = errorFromHttp(401, R"({"error":{"message":"bad key"}})");
  EXPECT_EQ(auth.errorCode, "auth");
  EXPECT_FALSE(auth.retryable);
  const auto plain = errorFromHttp(502, "<html>bad gateway</html>");
  EXPECT_EQ(plain.text, "HTTP 502");
  EXPECT_TRUE(plain.retryable);
}
