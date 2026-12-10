#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "od/core/agents/Agents.hpp"

namespace od::core::agents {

// Spec 10.1: the structured prompt one agent gives another. Rendered deterministically to Markdown.
struct HandoffPrompt {
  std::string id;
  std::int64_t createdUs = 0;
  std::string fromAgent;  // "orchestrator" for the project chat
  std::string toAgent = "new";
  std::string targetModel;  // empty = the project's default
  std::string role;
  std::string goal;
  struct Context {
    std::string summary;
    std::vector<std::string> messageIds;
    std::vector<std::string> artifacts;  // "<id or name>@v<N>" or just the id
    bool operator==(const Context&) const = default;
  } context;
  nlohmann::json inputs = nlohmann::json::array();
  std::vector<std::string> constraints;
  struct ExpectedOutput {
    std::string format = "markdown";  // text | markdown | json | files
    nlohmann::json schema;            // for json
    std::string doneCriteria;
    bool operator==(const ExpectedOutput&) const = default;
  } expectedOutput;
  std::vector<std::string> tools;
  std::vector<std::string> skills;
  std::vector<std::string> mcpServers;
  AgentPermissions permissions;
  Budget budget;
  std::optional<std::int64_t> deadlineUs;
  int priority = 2;
  std::string taskId;  // the task the receiving agent works on, if any

  [[nodiscard]] nlohmann::json toJson() const;
  // Throws std::invalid_argument for missing required fields or wrong types. The fixed security rules are never read
  // from JSON: render() always inserts the app's own text.
  [[nodiscard]] static HandoffPrompt fromJson(const nlohmann::json& j);
  // Required fields (spec 10.1) that are missing or empty.
  [[nodiscard]] std::vector<std::string> problems() const;
  [[nodiscard]] std::string render() const;
  bool operator==(const HandoffPrompt&) const = default;
};

// Spec 10.1 point 10: inserted by the app, not editable by agents.
[[nodiscard]] std::string_view handoffSecurityRules() noexcept;

// Spec 10.2 preview policy, per project.
enum class PreviewPolicy : std::uint8_t { Always, WhenPermissionsExpand, Never };
[[nodiscard]] std::string_view toString(PreviewPolicy p) noexcept;
[[nodiscard]] PreviewPolicy previewPolicyFromString(std::string_view text) noexcept;  // unknown = default
// when_permissions_expand: the handoff grants write/delete/execute/network/external effects, or adds MCP servers
// or skills.
[[nodiscard]] bool needsPreview(PreviewPolicy policy, const HandoffPrompt& prompt);

// The rendered shape of a handoff with placeholders for every field: the inspector diffs a prompt against it
// (spec 5.9.6), so what an agent filled in stands out from the fixed text.
[[nodiscard]] std::string handoffTemplate();

[[nodiscard]] std::string sha256Hex(std::string_view text);

}  // namespace od::core::agents
