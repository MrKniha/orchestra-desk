#pragma once

#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace od::core::mcp {

// JSON-RPC 2.0 (spec 8.1.1): requests, notifications, responses, errors and batches.
namespace rpc {
constexpr int kParseError = -32700;
constexpr int kInvalidRequest = -32600;
constexpr int kMethodNotFound = -32601;
constexpr int kInvalidParams = -32602;
constexpr int kInternalError = -32603;
// Client-side codes for failures that never reached the server.
constexpr int kTimeout = -32001;
constexpr int kDisconnected = -32002;
constexpr int kRateLimited = -32003;
constexpr int kCancelled = -32800;
}  // namespace rpc

struct RpcMessage {
  enum class Kind : std::uint8_t { Request, Notification, Result, Error, Invalid };
  Kind kind = Kind::Invalid;
  nlohmann::json id;  // number or string; null for notifications and some errors
  std::string method;
  nlohmann::json params;
  nlohmann::json result;
  int errorCode = 0;
  std::string errorMessage;  // Invalid: why the message was rejected
  nlohmann::json errorData;
};

// One frame of text: a single message or a batch array. Never throws.
[[nodiscard]] std::vector<RpcMessage> parseFrame(std::string_view text);
[[nodiscard]] std::vector<RpcMessage> parseValue(const nlohmann::json& value);

[[nodiscard]] nlohmann::json makeRequest(const nlohmann::json& id, std::string_view method, nlohmann::json params);
[[nodiscard]] nlohmann::json makeNotification(std::string_view method, nlohmann::json params);
[[nodiscard]] nlohmann::json makeResult(const nlohmann::json& id, nlohmann::json result);
[[nodiscard]] nlohmann::json makeError(const nlohmann::json& id, int code, std::string_view message);

}  // namespace od::core::mcp
