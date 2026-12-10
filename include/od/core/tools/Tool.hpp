#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

namespace od::core::tools {

// Spec 4.4: what a call may do. Drives the default permission policy (spec 11.2).
enum class RiskClass : std::uint8_t { Read, Write, Delete, Execute, Network, ExternalSideEffect };

[[nodiscard]] std::string_view toString(RiskClass risk) noexcept;
[[nodiscard]] std::optional<RiskClass> riskClassFromString(std::string_view text) noexcept;

// Write, delete, execute, network and external side effects: only the user may grant these (spec 11.1.3).
[[nodiscard]] constexpr bool isSideEffect(RiskClass risk) noexcept {
  return risk != RiskClass::Read;
}

struct ToolCall {
  std::string id;                  // the model's tool_use id
  std::string toolName;            // e.g. fs.write
  std::string source = "builtin";  // builtin | mcp:<server> | skill:<name>
  nlohmann::json arguments = nlohmann::json::object();
  std::string requestedByAgent;  // empty: the chat assistant
  RiskClass risk = RiskClass::Read;

  // "builtin:fs.write", "mcp:<server>:<tool>", "skill:<name>:<tool>": the key permission rules match.
  [[nodiscard]] std::string qualifiedName() const;
};

struct ToolResult {
  bool ok = false;
  std::string text;                                   // what the model sees
  nlohmann::json details = nlohmann::json::object();  // what the timeline shows (diff, sizes, exit code, …)
  bool untrusted = false;  // content from outside (web, process output, foreign files) taints the context
};

}  // namespace od::core::tools
