#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "od/core/chat/Chat.hpp"

class QObject;

namespace od::core::providers {

// Provider-independent request and stream format (spec 6.1). Adapters in infra translate it to each wire format.

struct Capabilities {
  bool streaming = true;
  bool toolUse = false;
  bool vision = false;
  bool systemPrompt = true;
  bool structuredOutput = false;
  bool reasoning = false;
  int maxContextTokens = 0;  // 0 = unknown
};

struct ModelInfo {
  std::string id;
  std::string displayName;
  int contextTokens = 0;  // 0 = unknown
};

struct ToolDefinition {
  std::string name;
  std::string description;
  nlohmann::json inputSchema = nlohmann::json::object();  // JSON Schema
};

struct ContentBlock {
  enum class Kind : std::uint8_t { Text, Image, ToolUse, ToolResult };
  Kind kind = Kind::Text;
  std::string text;       // Text; ToolResult content
  std::string mediaType;  // Image, e.g. image/png
  std::string data;       // Image, base64
  std::string toolUseId;  // ToolUse id; ToolResult reference
  std::string toolName;   // ToolUse
  nlohmann::json input;   // ToolUse arguments
  bool isError = false;   // ToolResult

  [[nodiscard]] static ContentBlock textBlock(std::string t) {
    ContentBlock b;
    b.text = std::move(t);
    return b;
  }
};

struct ChatMessage {
  chat::Role role = chat::Role::User;  // System messages go to ModelRequest::system
  std::vector<ContentBlock> content;

  [[nodiscard]] std::string plainText() const;
};

struct ModelRequest {
  std::string model;
  std::string system;
  std::vector<ChatMessage> messages;
  std::vector<ToolDefinition> tools;
  int maxTokens = 0;  // 0 = provider default
};

struct Usage {
  std::int64_t inputTokens = 0;
  std::int64_t outputTokens = 0;
};

struct StreamEvent {
  enum class Kind : std::uint8_t {
    MessageStart,  // model
    TextDelta,     // text
    ToolUseStart,  // toolId, toolName
    ToolUseDelta,  // toolId, text = partial JSON
    ToolUseEnd,    // toolId, toolName, input (parsed, {} if invalid)
    Reasoning,     // the model reasoned; never carries content (ADR-0003 point 6)
    Usage,         // usage (cumulative)
    MessageEnd,    // stopReason
    Error,         // errorCode, text = message, retryable
  };
  Kind kind = Kind::TextDelta;
  std::string text;
  std::string model;
  std::string toolId;
  std::string toolName;
  nlohmann::json input;
  Usage usage;
  std::string stopReason;
  std::string
      errorCode;  // auth, rate_limit, overloaded, server, network, timeout, invalid_request, cancelled, protocol
  bool retryable = false;
};

using StreamHandle = std::uint64_t;
using StreamCallback = std::function<void(const StreamEvent&)>;

// Callbacks run on the thread of `context`, never after cancel() returned on that thread, never after
// MessageEnd or Error, and never if `context` was destroyed. Every stream ends with exactly one
// MessageEnd or Error unless it is cancelled.
class IModelProvider {
 public:
  virtual ~IModelProvider() = default;

  [[nodiscard]] virtual std::string id() const = 0;
  [[nodiscard]] virtual std::string displayName() const = 0;
  [[nodiscard]] virtual Capabilities capabilities(const std::string& model) const = 0;

  using ModelsCallback = std::function<void(std::vector<ModelInfo> models, std::string error)>;
  virtual void listModels(QObject* context, ModelsCallback done) = 0;

  virtual StreamHandle stream(ModelRequest request, QObject* context, StreamCallback onEvent) = 0;
  virtual void cancel(StreamHandle handle) = 0;
  virtual void cancelAll() = 0;  // kill switch
};

// Owns the configured providers; the active one serves the chat.
class ProviderRegistry {
 public:
  void add(std::unique_ptr<IModelProvider> provider);
  [[nodiscard]] IModelProvider* find(const std::string& id) const;
  [[nodiscard]] std::vector<IModelProvider*> all() const;
  void cancelAll();

 private:
  std::map<std::string, std::unique_ptr<IModelProvider>> providers_;
};

}  // namespace od::core::providers
