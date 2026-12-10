// Fuzz target: JSON-RPC frame parser (spec 13.7). Invariants: never throws, every parsed message is
// classified, and re-encoding a valid message parses back to the same kind.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string_view>

#include "od/core/mcp/JsonRpc.hpp"

using od::core::mcp::RpcMessage;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const std::string_view text(reinterpret_cast<const char*>(data), size);
  for (const auto& m : od::core::mcp::parseFrame(text)) {
    nlohmann::json again;
    switch (m.kind) {
      case RpcMessage::Kind::Request:
        again = od::core::mcp::makeRequest(m.id, m.method, m.params);
        break;
      case RpcMessage::Kind::Notification:
        again = od::core::mcp::makeNotification(m.method, m.params);
        break;
      case RpcMessage::Kind::Result:
        again = od::core::mcp::makeResult(m.id, m.result);
        break;
      case RpcMessage::Kind::Error:
        again = od::core::mcp::makeError(m.id, m.errorCode, m.errorMessage);
        break;
      case RpcMessage::Kind::Invalid:
        continue;
    }
    const auto back = od::core::mcp::parseValue(again);
    if (back.size() != 1 || back[0].kind != m.kind) {
      std::abort();
    }
  }
  return 0;
}
