#include "od/infra/providers/Adapters.hpp"

#include <map>
#include <stdexcept>

#include "od/core/providers/Retry.hpp"
#include "od/infra/net/StreamParsers.hpp"

namespace od::infra::providers {

using core::chat::Role;
using core::providers::ContentBlock;
using json = nlohmann::json;
using Kind = StreamEvent::Kind;

namespace {

constexpr int kAnthropicDefaultMaxTokens = 64000;  // streaming, so no HTTP timeout concerns

std::string trimSlash(std::string s) {
  while (!s.empty() && s.back() == '/') {
    s.pop_back();
  }
  return s;
}

QUrl endpoint(const ProviderSettings& s, const std::string& fallbackBase, std::string_view path) {
  const std::string base = trimSlash(s.baseUrl.empty() ? fallbackBase : s.baseUrl);
  return QUrl(QString::fromStdString(base + std::string(path)));
}

QByteArray body(const json& j) {
  return QByteArray::fromStdString(j.dump());
}

StreamEvent event(Kind k) {
  StreamEvent e;
  e.kind = k;
  return e;
}

StreamEvent error(std::string code, std::string message, bool retryable) {
  StreamEvent e = event(Kind::Error);
  e.errorCode = std::move(code);
  e.text = std::move(message);
  e.retryable = retryable;
  return e;
}

json parseToolInput(const std::string& partial) {
  if (partial.empty()) {
    return json::object();
  }
  auto j = json::parse(partial, nullptr, false);
  return j.is_discarded() || !j.is_object() ? json::object() : j;
}

std::string str(const json& j, const char* key) {
  const auto it = j.find(key);
  return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}

// Typed lookups for untrusted input: a field of the wrong type reads as absent, so nothing throws.
const json& obj(const json& j, const char* key) {
  static const json empty = json::object();
  const auto it = j.find(key);
  return it != j.end() && it->is_object() ? *it : empty;
}

const json& arr(const json& j, const char* key) {
  static const json empty = json::array();
  const auto it = j.find(key);
  return it != j.end() && it->is_array() ? *it : empty;
}

bool flag(const json& j, const char* key) {
  const auto it = j.find(key);
  return it != j.end() && it->is_boolean() && it->get<bool>();
}

std::int64_t num(const json& j, const char* key) {
  const auto it = j.find(key);
  return it != j.end() && it->is_number_integer() ? it->get<std::int64_t>() : 0;
}

// ---------------------------------------------------------------- Anthropic Messages API

json anthropicContent(const core::providers::ChatMessage& m) {
  json content = json::array();
  for (const auto& b : m.content) {
    switch (b.kind) {
      case ContentBlock::Kind::Text:
        if (!b.text.empty()) {
          content.push_back({{"type", "text"}, {"text", b.text}});
        }
        break;
      case ContentBlock::Kind::Image:
        content.push_back(
            {{"type", "image"}, {"source", {{"type", "base64"}, {"media_type", b.mediaType}, {"data", b.data}}}});
        break;
      case ContentBlock::Kind::ToolUse:
        content.push_back({{"type", "tool_use"},
                           {"id", b.toolUseId},
                           {"name", b.toolName},
                           {"input", b.input.is_object() ? b.input : json::object()}});
        break;
      case ContentBlock::Kind::ToolResult:
        content.push_back(
            {{"type", "tool_result"}, {"tool_use_id", b.toolUseId}, {"content", b.text}, {"is_error", b.isError}});
        break;
    }
  }
  return content;
}

class AnthropicDecoder final : public StreamDecoder {
 public:
  void feed(std::string_view bytes, std::vector<StreamEvent>& out) override {
    parser_.feed(bytes, [&](net::SseEvent&& e) { handle(e, out); });
    if (parser_.overflowed() && !done_) {
      done_ = true;
      out.push_back(error("protocol", "stream event too large", false));
    }
  }

  void finish(std::vector<StreamEvent>& out) override {
    if (!done_) {
      done_ = true;
      out.push_back(error("protocol", "stream ended before message_stop", true));
    }
  }

 private:
  struct Block {
    std::string type;
    std::string id;
    std::string name;
    std::string json;
  };

  void handle(const net::SseEvent& sse, std::vector<StreamEvent>& out) {
    if (done_) {
      return;
    }
    const auto j = json::parse(sse.data, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
      done_ = true;
      out.push_back(error("protocol", "invalid JSON in stream", false));
      return;
    }
    const std::string type = str(j, "type");
    if (type == "message_start") {
      const auto& msg = obj(j, "message");
      StreamEvent s = event(Kind::MessageStart);
      s.model = str(msg, "model");
      out.push_back(std::move(s));
      const auto& usage = obj(msg, "usage");
      usage_.inputTokens = num(usage, "input_tokens");
      usage_.outputTokens = num(usage, "output_tokens");
    } else if (type == "content_block_start") {
      const auto& cb = obj(j, "content_block");
      Block b{str(cb, "type"), str(cb, "id"), str(cb, "name"), {}};
      if (b.type == "tool_use") {
        StreamEvent s = event(Kind::ToolUseStart);
        s.toolId = b.id;
        s.toolName = b.name;
        out.push_back(std::move(s));
      } else if (b.type == "text" && !str(cb, "text").empty()) {
        StreamEvent s = event(Kind::TextDelta);
        s.text = str(cb, "text");
        out.push_back(std::move(s));
      }
      blocks_[num(j, "index")] = std::move(b);
    } else if (type == "content_block_delta") {
      const auto& d = obj(j, "delta");
      const std::string dt = str(d, "type");
      auto& b = blocks_[num(j, "index")];
      if (dt == "text_delta") {
        StreamEvent s = event(Kind::TextDelta);
        s.text = str(d, "text");
        out.push_back(std::move(s));
      } else if (dt == "input_json_delta") {
        const std::string part = str(d, "partial_json");
        b.json += part;
        StreamEvent s = event(Kind::ToolUseDelta);
        s.toolId = b.id;
        s.text = part;
        out.push_back(std::move(s));
      }
      // thinking_delta / signature_delta: reasoning content never leaves the adapter (ADR-0003 point 6).
    } else if (type == "content_block_stop") {
      const auto it = blocks_.find(num(j, "index"));
      if (it != blocks_.end()) {
        if (it->second.type == "tool_use") {
          StreamEvent s = event(Kind::ToolUseEnd);
          s.toolId = it->second.id;
          s.toolName = it->second.name;
          s.input = parseToolInput(it->second.json);
          out.push_back(std::move(s));
        } else if (it->second.type == "thinking" || it->second.type == "redacted_thinking") {
          out.push_back(event(Kind::Reasoning));
        }
        blocks_.erase(it);
      }
    } else if (type == "message_delta") {
      stopReason_ = str(obj(j, "delta"), "stop_reason");
      const auto& usage = obj(j, "usage");
      if (usage.contains("output_tokens")) {
        usage_.outputTokens = num(usage, "output_tokens");
      }
      if (usage.contains("input_tokens")) {
        usage_.inputTokens = num(usage, "input_tokens");
      }
      StreamEvent s = event(Kind::Usage);
      s.usage = usage_;
      out.push_back(std::move(s));
    } else if (type == "message_stop") {
      done_ = true;
      StreamEvent s = event(Kind::MessageEnd);
      s.stopReason = stopReason_.empty() ? "end_turn" : stopReason_;
      out.push_back(std::move(s));
    } else if (type == "error") {
      done_ = true;
      const auto& e = obj(j, "error");
      const std::string et = str(e, "type");
      const bool retryable = et == "overloaded_error" || et == "rate_limit_error" || et == "api_error";
      const std::string code = et == "overloaded_error"   ? "overloaded"
                               : et == "rate_limit_error" ? "rate_limit"
                               : et == "api_error"        ? "server"
                                                          : "invalid_request";
      out.push_back(error(code, str(e, "message"), retryable));
    }
    // ping and unknown future events are ignored.
  }

  net::SseParser parser_;
  std::map<std::int64_t, Block> blocks_;
  core::providers::Usage usage_;
  std::string stopReason_;
  bool done_ = false;
};

class AnthropicAdapter final : public ProtocolAdapter {
 public:
  [[nodiscard]] bool needsApiKey() const override { return true; }
  [[nodiscard]] std::string defaultBaseUrl() const override { return "https://api.anthropic.com"; }

  [[nodiscard]] Capabilities capabilities(const std::string& model) const override {
    Capabilities c;
    c.toolUse = true;
    c.vision = true;
    c.structuredOutput = true;
    c.reasoning = true;
    c.maxContextTokens = model.find("haiku-4-5") != std::string::npos ? 200000 : 1000000;
    return c;
  }

  [[nodiscard]] net::HttpRequest streamRequest(const ModelRequest& r, const ProviderSettings& s,
                                               const std::string& apiKey) const override {
    json j{{"model", r.model.empty() ? s.model : r.model},
           {"max_tokens", r.maxTokens > 0         ? r.maxTokens
                          : s.maxOutputTokens > 0 ? s.maxOutputTokens
                                                  : kAnthropicDefaultMaxTokens},
           {"stream", true}};
    // No temperature/top_p/top_k: API version 2026-10-21 rejects them. Thinking is left to the model default
    // (adaptive where supported); its content is dropped by the decoder.
    if (!r.system.empty()) {
      j["system"] = r.system;
    }
    json messages = json::array();
    for (const auto& m : r.messages) {
      if (m.role == Role::System) {
        continue;
      }
      json content = anthropicContent(m);
      if (content.empty()) {
        continue;
      }
      messages.push_back({{"role", m.role == Role::Assistant ? "assistant" : "user"}, {"content", std::move(content)}});
    }
    j["messages"] = std::move(messages);
    if (!r.tools.empty()) {
      json tools = json::array();
      for (const auto& t : r.tools) {
        tools.push_back({{"name", t.name}, {"description", t.description}, {"input_schema", t.inputSchema}});
      }
      j["tools"] = std::move(tools);
    }
    net::HttpRequest h;
    h.url = endpoint(s, defaultBaseUrl(), "/v1/messages");
    h.headers = {{"content-type", "application/json"},
                 {"accept", "text/event-stream"},
                 {"anthropic-version", "2026-10-21"},
                 {"x-api-key", QByteArray::fromStdString(apiKey)}};
    h.body = body(j);
    return h;
  }

  [[nodiscard]] net::HttpRequest modelsRequest(const ProviderSettings& s, const std::string& apiKey) const override {
    net::HttpRequest h;
    h.method = "GET";
    h.url = endpoint(s, defaultBaseUrl(), "/v1/models?limit=100");
    h.headers = {{"anthropic-version", "2026-10-21"}, {"x-api-key", QByteArray::fromStdString(apiKey)}};
    h.transferTimeout = std::chrono::milliseconds(30000);
    return h;
  }

  [[nodiscard]] std::vector<ModelInfo> parseModels(const QByteArray& raw) const override {
    const json j = json::parse(raw.toStdString());
    std::vector<ModelInfo> out;
    for (const auto& m : arr(j, "data")) {
      out.push_back({str(m, "id"), str(m, "display_name"), static_cast<int>(num(m, "max_input_tokens"))});
    }
    return out;
  }

  [[nodiscard]] std::unique_ptr<StreamDecoder> decoder() const override { return std::make_unique<AnthropicDecoder>(); }
};

// ---------------------------------------------------------------- OpenAI-compatible Chat Completions

json openAiTools(const std::vector<core::providers::ToolDefinition>& tools) {
  json out = json::array();
  for (const auto& t : tools) {
    out.push_back({{"type", "function"},
                   {"function", {{"name", t.name}, {"description", t.description}, {"parameters", t.inputSchema}}}});
  }
  return out;
}

class OpenAiDecoder final : public StreamDecoder {
 public:
  void feed(std::string_view bytes, std::vector<StreamEvent>& out) override {
    parser_.feed(bytes, [&](net::SseEvent&& e) { handle(e, out); });
    if (parser_.overflowed() && !done_) {
      done_ = true;
      out.push_back(error("protocol", "stream event too large", false));
    }
  }

  void finish(std::vector<StreamEvent>& out) override {
    if (done_) {
      return;
    }
    done_ = true;
    if (finishReason_.empty()) {
      out.push_back(error("protocol", "stream ended before [DONE]", true));
      return;
    }
    end(out);  // some servers omit [DONE]
  }

 private:
  struct Call {
    std::string id;
    std::string name;
    std::string args;
    bool started = false;
  };

  void end(std::vector<StreamEvent>& out) {
    closeTools(out);
    StreamEvent s = event(Kind::MessageEnd);
    s.stopReason = finishReason_ == "stop" ? "end_turn" : finishReason_ == "tool_calls" ? "tool_use" : finishReason_;
    out.push_back(std::move(s));
  }

  void closeTools(std::vector<StreamEvent>& out) {
    for (auto& [index, c] : calls_) {
      if (c.started) {
        StreamEvent s = event(Kind::ToolUseEnd);
        s.toolId = c.id;
        s.toolName = c.name;
        s.input = parseToolInput(c.args);
        out.push_back(std::move(s));
      }
    }
    calls_.clear();
  }

  void handle(const net::SseEvent& sse, std::vector<StreamEvent>& out) {
    if (done_) {
      return;
    }
    if (sse.data == "[DONE]") {
      done_ = true;
      end(out);
      return;
    }
    const auto j = json::parse(sse.data, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
      done_ = true;
      out.push_back(error("protocol", "invalid JSON in stream", false));
      return;
    }
    if (j.contains("error")) {
      done_ = true;
      const auto& e = j["error"];
      out.push_back(error("server", e.is_object() ? str(e, "message") : e.dump(), false));
      return;
    }
    if (!started_) {
      started_ = true;
      StreamEvent s = event(Kind::MessageStart);
      s.model = str(j, "model");
      out.push_back(std::move(s));
    }
    if (j.contains("usage") && j["usage"].is_object()) {
      StreamEvent s = event(Kind::Usage);
      s.usage.inputTokens = num(j["usage"], "prompt_tokens");
      s.usage.outputTokens = num(j["usage"], "completion_tokens");
      out.push_back(std::move(s));
    }
    const auto choices = arr(j, "choices");
    if (choices.empty() || !choices[0].is_object()) {
      return;
    }
    const auto& choice = choices[0];
    const auto& delta = obj(choice, "delta");
    if (!reasoned_ && (!str(delta, "reasoning_content").empty() || !str(delta, "reasoning").empty())) {
      reasoned_ = true;  // content is dropped (ADR-0003 point 6)
      out.push_back(event(Kind::Reasoning));
    }
    if (const std::string text = str(delta, "content"); !text.empty()) {
      StreamEvent s = event(Kind::TextDelta);
      s.text = text;
      out.push_back(std::move(s));
    }
    for (const auto& tc : arr(delta, "tool_calls")) {
      auto& c = calls_[num(tc, "index")];
      if (const std::string id = str(tc, "id"); !id.empty()) {
        c.id = id;
      }
      const auto& fn = obj(tc, "function");
      if (const std::string name = str(fn, "name"); !name.empty()) {
        c.name = name;
      }
      if (!c.started && !c.name.empty()) {
        c.started = true;
        if (c.id.empty()) {
          c.id = "call_" + std::to_string(++generatedIds_);
        }
        StreamEvent s = event(Kind::ToolUseStart);
        s.toolId = c.id;
        s.toolName = c.name;
        out.push_back(std::move(s));
      }
      if (const std::string args = str(fn, "arguments"); !args.empty()) {
        c.args += args;
        StreamEvent s = event(Kind::ToolUseDelta);
        s.toolId = c.id;
        s.text = args;
        out.push_back(std::move(s));
      }
    }
    if (const std::string fr = str(choice, "finish_reason"); !fr.empty()) {
      finishReason_ = fr;
      closeTools(out);
    }
  }

  net::SseParser parser_;
  std::map<std::int64_t, Call> calls_;
  std::string finishReason_;
  int generatedIds_ = 0;
  bool started_ = false;
  bool reasoned_ = false;
  bool done_ = false;
};

class OpenAiAdapter final : public ProtocolAdapter {
 public:
  [[nodiscard]] bool needsApiKey() const override { return true; }  // optional for local servers
  [[nodiscard]] std::string defaultBaseUrl() const override { return "https://api.openai.com/v1"; }

  [[nodiscard]] Capabilities capabilities(const std::string& /*model*/) const override {
    Capabilities c;
    c.toolUse = true;
    return c;
  }

  [[nodiscard]] net::HttpRequest streamRequest(const ModelRequest& r, const ProviderSettings& s,
                                               const std::string& apiKey) const override {
    json messages = json::array();
    if (!r.system.empty()) {
      messages.push_back({{"role", "system"}, {"content", r.system}});
    }
    for (const auto& m : r.messages) {
      json textParts = json::array();
      json toolCalls = json::array();
      bool hasImage = false;
      std::string text;
      for (const auto& b : m.content) {
        switch (b.kind) {
          case ContentBlock::Kind::Text:
            text += b.text;
            textParts.push_back({{"type", "text"}, {"text", b.text}});
            break;
          case ContentBlock::Kind::Image:
            hasImage = true;
            textParts.push_back(
                {{"type", "image_url"}, {"image_url", {{"url", "data:" + b.mediaType + ";base64," + b.data}}}});
            break;
          case ContentBlock::Kind::ToolUse:
            toolCalls.push_back({{"id", b.toolUseId},
                                 {"type", "function"},
                                 {"function", {{"name", b.toolName}, {"arguments", b.input.dump()}}}});
            break;
          case ContentBlock::Kind::ToolResult:
            messages.push_back({{"role", "tool"}, {"tool_call_id", b.toolUseId}, {"content", b.text}});
            break;
        }
      }
      if (m.role == Role::Assistant) {
        json a{{"role", "assistant"}, {"content", text}};
        if (!toolCalls.empty()) {
          a["tool_calls"] = std::move(toolCalls);
        }
        messages.push_back(std::move(a));
      } else if (m.role == Role::User && (!text.empty() || hasImage)) {
        messages.push_back({{"role", "user"}, {"content", hasImage ? textParts : json(text)}});
      }
    }
    json j{{"model", r.model.empty() ? s.model : r.model},
           {"stream", true},
           {"stream_options", {{"include_usage", true}}},
           {"messages", std::move(messages)}};
    if (const int max = r.maxTokens > 0 ? r.maxTokens : s.maxOutputTokens; max > 0) {
      j["max_tokens"] = max;
    }
    if (!r.tools.empty()) {
      j["tools"] = openAiTools(r.tools);
    }
    net::HttpRequest h;
    h.url = endpoint(s, defaultBaseUrl(), "/chat/completions");
    h.headers = {{"content-type", "application/json"}, {"accept", "text/event-stream"}};
    if (!apiKey.empty()) {
      h.headers.emplace_back("authorization", QByteArray::fromStdString("Bearer " + apiKey));
    }
    h.body = body(j);
    return h;
  }

  [[nodiscard]] net::HttpRequest modelsRequest(const ProviderSettings& s, const std::string& apiKey) const override {
    net::HttpRequest h;
    h.method = "GET";
    h.url = endpoint(s, defaultBaseUrl(), "/models");
    if (!apiKey.empty()) {
      h.headers.emplace_back("authorization", QByteArray::fromStdString("Bearer " + apiKey));
    }
    h.transferTimeout = std::chrono::milliseconds(30000);
    return h;
  }

  [[nodiscard]] std::vector<ModelInfo> parseModels(const QByteArray& raw) const override {
    const json j = json::parse(raw.toStdString());
    std::vector<ModelInfo> out;
    for (const auto& m : arr(j, "data")) {
      out.push_back({str(m, "id"), str(m, "id"), 0});
    }
    return out;
  }

  [[nodiscard]] std::unique_ptr<StreamDecoder> decoder() const override { return std::make_unique<OpenAiDecoder>(); }
};

// ---------------------------------------------------------------- Ollama (/api/chat, NDJSON)

class OllamaDecoder final : public StreamDecoder {
 public:
  void feed(std::string_view bytes, std::vector<StreamEvent>& out) override {
    parser_.feed(bytes, [&](json&& j) { handle(j, out); }, [&](const std::string& e) { fail(e, out); });
  }

  void finish(std::vector<StreamEvent>& out) override {
    parser_.finish([&](json&& j) { handle(j, out); }, [&](const std::string& e) { fail(e, out); });
    if (!done_) {
      done_ = true;
      out.push_back(error("protocol", "stream ended before done", true));
    }
  }

 private:
  void fail(const std::string& message, std::vector<StreamEvent>& out) {
    if (!done_) {
      done_ = true;
      out.push_back(error("protocol", message, false));
    }
  }

  void handle(const json& j, std::vector<StreamEvent>& out) {
    if (done_ || !j.is_object()) {
      return;
    }
    if (j.contains("error")) {
      done_ = true;
      out.push_back(error("server", j["error"].is_string() ? j["error"].get<std::string>() : j["error"].dump(), false));
      return;
    }
    if (!started_) {
      started_ = true;
      StreamEvent s = event(Kind::MessageStart);
      s.model = str(j, "model");
      out.push_back(std::move(s));
    }
    const auto& msg = obj(j, "message");
    if (!reasoned_ && !str(msg, "thinking").empty()) {
      reasoned_ = true;
      out.push_back(event(Kind::Reasoning));
    }
    if (const std::string text = str(msg, "content"); !text.empty()) {
      StreamEvent s = event(Kind::TextDelta);
      s.text = text;
      out.push_back(std::move(s));
    }
    for (const auto& tc : arr(msg, "tool_calls")) {
      const auto& fn = obj(tc, "function");
      StreamEvent start = event(Kind::ToolUseStart);
      start.toolId = "call_" + std::to_string(++toolIds_);
      start.toolName = str(fn, "name");
      StreamEvent end = start;
      end.kind = Kind::ToolUseEnd;
      const auto args = obj(fn, "arguments");
      end.input = args.is_object() ? args : json::object();
      out.push_back(std::move(start));
      out.push_back(std::move(end));
      sawTool_ = true;
    }
    if (flag(j, "done")) {
      done_ = true;
      StreamEvent u = event(Kind::Usage);
      u.usage.inputTokens = num(j, "prompt_eval_count");
      u.usage.outputTokens = num(j, "eval_count");
      out.push_back(std::move(u));
      StreamEvent e = event(Kind::MessageEnd);
      const std::string reason = str(j, "done_reason");
      e.stopReason = sawTool_ ? "tool_use" : (reason.empty() || reason == "stop") ? "end_turn" : reason;
      out.push_back(std::move(e));
    }
  }

  net::NdjsonParser parser_;
  int toolIds_ = 0;
  bool started_ = false;
  bool reasoned_ = false;
  bool sawTool_ = false;
  bool done_ = false;
};

class OllamaAdapter final : public ProtocolAdapter {
 public:
  [[nodiscard]] bool needsApiKey() const override { return false; }
  [[nodiscard]] std::string defaultBaseUrl() const override { return "http://localhost:11434"; }

  [[nodiscard]] Capabilities capabilities(const std::string& /*model*/) const override {
    Capabilities c;
    c.toolUse = true;
    return c;
  }

  [[nodiscard]] net::HttpRequest streamRequest(const ModelRequest& r, const ProviderSettings& s,
                                               const std::string& apiKey) const override {
    json messages = json::array();
    if (!r.system.empty()) {
      messages.push_back({{"role", "system"}, {"content", r.system}});
    }
    for (const auto& m : r.messages) {
      std::string text;
      json images = json::array();
      json toolCalls = json::array();
      for (const auto& b : m.content) {
        switch (b.kind) {
          case ContentBlock::Kind::Text:
            text += b.text;
            break;
          case ContentBlock::Kind::Image:
            images.push_back(b.data);
            break;
          case ContentBlock::Kind::ToolUse:
            toolCalls.push_back({{"function", {{"name", b.toolName}, {"arguments", b.input}}}});
            break;
          case ContentBlock::Kind::ToolResult:
            messages.push_back({{"role", "tool"}, {"content", b.text}});
            break;
        }
      }
      if (m.role == Role::System || (text.empty() && images.empty() && toolCalls.empty())) {
        continue;
      }
      json o{{"role", m.role == Role::Assistant ? "assistant" : "user"}, {"content", text}};
      if (!images.empty()) {
        o["images"] = std::move(images);
      }
      if (!toolCalls.empty()) {
        o["tool_calls"] = std::move(toolCalls);
      }
      messages.push_back(std::move(o));
    }
    json j{{"model", r.model.empty() ? s.model : r.model}, {"stream", true}, {"messages", std::move(messages)}};
    if (const int max = r.maxTokens > 0 ? r.maxTokens : s.maxOutputTokens; max > 0) {
      j["options"] = {{"num_predict", max}};
    }
    if (!r.tools.empty()) {
      j["tools"] = openAiTools(r.tools);
    }
    net::HttpRequest h;
    h.url = endpoint(s, defaultBaseUrl(), "/api/chat");
    h.headers = {{"content-type", "application/json"}, {"accept", "application/x-ndjson"}};
    if (!apiKey.empty()) {  // e.g. behind an authenticating proxy
      h.headers.emplace_back("authorization", QByteArray::fromStdString("Bearer " + apiKey));
    }
    h.body = body(j);
    h.transferTimeout = std::chrono::milliseconds(300000);  // local models can load slowly
    return h;
  }

  [[nodiscard]] net::HttpRequest modelsRequest(const ProviderSettings& s, const std::string& apiKey) const override {
    net::HttpRequest h;
    h.method = "GET";
    h.url = endpoint(s, defaultBaseUrl(), "/api/tags");
    if (!apiKey.empty()) {
      h.headers.emplace_back("authorization", QByteArray::fromStdString("Bearer " + apiKey));
    }
    h.transferTimeout = std::chrono::milliseconds(30000);
    return h;
  }

  [[nodiscard]] std::vector<ModelInfo> parseModels(const QByteArray& raw) const override {
    const json j = json::parse(raw.toStdString());
    std::vector<ModelInfo> out;
    for (const auto& m : arr(j, "models")) {
      out.push_back({str(m, "name"), str(m, "name"), 0});
    }
    return out;
  }

  [[nodiscard]] std::unique_ptr<StreamDecoder> decoder() const override { return std::make_unique<OllamaDecoder>(); }
};

}  // namespace

std::unique_ptr<ProtocolAdapter> makeAnthropicAdapter() {
  return std::make_unique<AnthropicAdapter>();
}
std::unique_ptr<ProtocolAdapter> makeOpenAiAdapter() {
  return std::make_unique<OpenAiAdapter>();
}
std::unique_ptr<ProtocolAdapter> makeOllamaAdapter() {
  return std::make_unique<OllamaAdapter>();
}

StreamEvent errorFromHttp(int status, const QByteArray& raw) {
  std::string message;
  const auto j = json::parse(raw.toStdString(), nullptr, false);
  if (!j.is_discarded() && j.is_object()) {
    if (j.contains("error")) {
      const auto& e = j["error"];
      message = e.is_string() ? e.get<std::string>() : e.is_object() ? str(e, "message") : std::string();
    }
    if (message.empty()) {
      message = str(j, "message");
    }
  }
  if (message.empty()) {
    message = "HTTP " + std::to_string(status);
  }
  std::string code = "server";
  if (status == 401 || status == 403) {
    code = "auth";
  } else if (status == 429) {
    code = "rate_limit";
  } else if (status == 529 || status == 503) {
    code = "overloaded";
  } else if (status >= 400 && status < 500) {
    code = "invalid_request";
  }
  return error(code, message, core::providers::RetryPolicy::isRetryableStatus(status));
}

}  // namespace od::infra::providers
