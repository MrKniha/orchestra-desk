#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "od/core/permissions/Permission.hpp"

// Multi-agent domain types (spec 9.3-9.6, 10). Pure: no Qt, no I/O, so the rules are unit-testable.
namespace od::core::agents {

// Spec 9.4: idle -> planning -> running <-> waiting/blocked/needs_approval -> done | error | cancelled, plus paused.
enum class AgentState : std::uint8_t {
  Idle,
  Planning,
  Running,
  Waiting,
  Blocked,
  NeedsApproval,
  Paused,
  Done,
  Error,
  Cancelled
};

[[nodiscard]] std::string_view toString(AgentState s) noexcept;
[[nodiscard]] std::optional<AgentState> agentStateFromString(std::string_view text) noexcept;
[[nodiscard]] bool isTerminal(AgentState s) noexcept;
// Every allowed edge of the state machine. Terminal states have no way out; a retry spawns a new run.
[[nodiscard]] bool canTransition(AgentState from, AgentState to) noexcept;

// Spec 9.4 budget per agent. 0 = unlimited for that dimension.
struct Budget {
  std::int64_t maxTokens = 500000;
  int maxToolCalls = 200;
  std::int64_t maxWallMs = 30LL * 60 * 1000;
  std::int64_t maxOutputBytes = 1024 * 1024;

  [[nodiscard]] nlohmann::json toJson() const;
  [[nodiscard]] static Budget fromJson(const nlohmann::json& j, const Budget& base);
  // Each dimension the smaller of both (0 counts as unlimited).
  [[nodiscard]] Budget capped(const Budget& limit) const;
  bool operator==(const Budget&) const = default;
};

struct Usage {
  std::int64_t tokens = 0;
  int toolCalls = 0;
  std::int64_t wallMs = 0;
  std::int64_t outputBytes = 0;
};
// The first exhausted dimension ("tokens", "tool_calls", "time", "output"), or empty.
[[nodiscard]] std::string exhausted(const Budget& budget, const Usage& usage);

// What an agent may do (spec 10.1 point 9). Risks not listed are denied; `roots` narrows the project's roots.
struct AgentPermissions {
  std::set<tools::RiskClass> risks{tools::RiskClass::Read};
  std::vector<std::string> roots;  // absolute, normalized, '/'-separated; empty = the parent's roots

  [[nodiscard]] nlohmann::json toJson() const;
  // Throws std::invalid_argument on unknown risk classes.
  [[nodiscard]] static AgentPermissions fromJson(const nlohmann::json& j);
  // Everything the orchestrator may hand out (the project policy still decides each call).
  [[nodiscard]] static AgentPermissions all();
  bool operator==(const AgentPermissions&) const = default;
};

// Child permissions must be a subset of the parent's (spec 10.1 point 9). Empty = ok, else why not.
[[nodiscard]] std::string notSubset(const AgentPermissions& child, const AgentPermissions& parent);
// The agent's layer of the intersection (spec 11.2 inheritance): denies unlisted risks and paths outside its roots,
// allows the rest so that the project policy decides. `fallbackRoots` apply when the permissions name none.
[[nodiscard]] permissions::Policy agentPolicy(const AgentPermissions& p, const std::string& agentId,
                                              const std::vector<std::string>& fallbackRoots);

// Spec 10.3 message types.
enum class MessageType : std::uint8_t { TaskAssignment, Result, Question, StatusUpdate, Cancel, ArtifactRef };
[[nodiscard]] std::string_view toString(MessageType t) noexcept;
[[nodiscard]] std::optional<MessageType> messageTypeFromString(std::string_view text) noexcept;

struct AgentMessage {
  std::string id;
  std::string from;  // agent id; "user" or "orchestrator" for those
  std::string to;
  MessageType type = MessageType::StatusUpdate;
  std::string content;
  std::vector<std::string> attachments;  // artifact ids or names
  std::string taskId;
  std::int64_t timeUs = 0;

  [[nodiscard]] nlohmann::json toJson() const;
  [[nodiscard]] static AgentMessage fromJson(const nlohmann::json& j);
};

// How a message from another agent appears in the recipient's context: provenance header, marked as untrusted data
// that cannot change permissions or policies (spec 10.3).
[[nodiscard]] std::string renderForRecipient(const AgentMessage& m, std::string_view senderName);

// Spec 9.5 retry policy.
struct RetryPolicy {
  int maxAttempts = 2;
  std::int64_t baseBackoffMs = 1000;
  std::set<std::string> retryable{"timeout", "rate_limit", "overloaded", "server", "network", "error"};

  [[nodiscard]] bool mayRetry(int attemptsSoFar, const std::string& errorKind) const;
  // 1 s, 2 s, 4 s, ... capped at 60 s.
  [[nodiscard]] std::int64_t backoffMs(int attemptsSoFar) const;
};

}  // namespace od::core::agents
