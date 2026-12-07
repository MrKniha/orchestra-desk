#include "od/core/events/ActivityEvent.hpp"

#include <array>
#include <utility>

namespace od::core::events {
namespace {

template <typename E, std::size_t N>
using Table = std::array<std::pair<E, std::string_view>, N>;

constexpr Table<EventType, 17> kTypes{{
    {EventType::Message, "message"},
    {EventType::Plan, "plan"},
    {EventType::ToolCall, "tool_call"},
    {EventType::ToolResult, "tool_result"},
    {EventType::McpRequest, "mcp_request"},
    {EventType::McpResponse, "mcp_response"},
    {EventType::McpNotification, "mcp_notification"},
    {EventType::FileChange, "file_change"},
    {EventType::PermissionRequest, "permission_request"},
    {EventType::PermissionDecision, "permission_decision"},
    {EventType::AgentStateChange, "agent_state_change"},
    {EventType::Handoff, "handoff"},
    {EventType::ArtifactCreated, "artifact_created"},
    {EventType::Error, "error"},
    {EventType::KillSwitch, "kill_switch"},
    {EventType::SkillUsed, "skill_used"},
    {EventType::ModelReasoned, "model_reasoned"},
}};

constexpr Table<EventStatus, 6> kStatuses{{
    {EventStatus::Pending, "pending"},
    {EventStatus::Running, "running"},
    {EventStatus::Ok, "ok"},
    {EventStatus::Error, "error"},
    {EventStatus::Cancelled, "cancelled"},
    {EventStatus::AwaitingApproval, "awaiting_approval"},
}};

constexpr Table<TrustLevel, 2> kTrust{{
    {TrustLevel::Trusted, "trusted"},
    {TrustLevel::Untrusted, "untrusted"},
}};

template <typename E, std::size_t N>
constexpr std::string_view lookup(const Table<E, N>& table, E value) noexcept {
  for (const auto& [e, s] : table) {
    if (e == value) {
      return s;
    }
  }
  return "unknown";
}

template <typename E, std::size_t N>
constexpr std::optional<E> reverse(const Table<E, N>& table, std::string_view text) noexcept {
  for (const auto& [e, s] : table) {
    if (s == text) {
      return e;
    }
  }
  return std::nullopt;
}

}  // namespace

std::string_view toString(EventType type) noexcept {
  return lookup(kTypes, type);
}
std::string_view toString(EventStatus status) noexcept {
  return lookup(kStatuses, status);
}
std::string_view toString(TrustLevel trust) noexcept {
  return lookup(kTrust, trust);
}

std::optional<EventType> eventTypeFromString(std::string_view text) noexcept {
  return reverse(kTypes, text);
}
std::optional<EventStatus> eventStatusFromString(std::string_view text) noexcept {
  return reverse(kStatuses, text);
}
std::optional<TrustLevel> trustLevelFromString(std::string_view text) noexcept {
  return reverse(kTrust, text);
}

}  // namespace od::core::events
