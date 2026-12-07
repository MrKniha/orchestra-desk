#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace od::core::events {

// Spec 4.4. Persisted append-only (ADR-0003); full EventBus arrives in M1.
enum class EventType : std::uint8_t {
  Message,
  Plan,
  ToolCall,
  ToolResult,
  McpRequest,
  McpResponse,
  McpNotification,
  FileChange,
  PermissionRequest,
  PermissionDecision,
  AgentStateChange,
  Handoff,
  ArtifactCreated,
  Error,
  KillSwitch,
  SkillUsed,
  ModelReasoned,  // neutral "model reasoned (n s)" marker, never carries content
};

enum class EventStatus : std::uint8_t { Pending, Running, Ok, Error, Cancelled, AwaitingApproval };

enum class TrustLevel : std::uint8_t { Trusted, Untrusted };

[[nodiscard]] std::string_view toString(EventType type) noexcept;
[[nodiscard]] std::string_view toString(EventStatus status) noexcept;
[[nodiscard]] std::string_view toString(TrustLevel trust) noexcept;

[[nodiscard]] std::optional<EventType> eventTypeFromString(std::string_view text) noexcept;
[[nodiscard]] std::optional<EventStatus> eventStatusFromString(std::string_view text) noexcept;
[[nodiscard]] std::optional<TrustLevel> trustLevelFromString(std::string_view text) noexcept;

struct ActivityEvent {
  std::int64_t seq = 0;  // storage cursor (events.seq); 0 until persisted
  std::string id;        // UUIDv7
  std::string projectId;
  std::optional<std::string> agentId;
  std::optional<std::string> taskId;
  std::optional<std::string> parentEventId;
  std::int64_t wallTimeUs = 0;       // microseconds since Unix epoch
  std::int64_t monotonicTimeUs = 0;  // microseconds, steady clock
  EventType type = EventType::Message;
  EventStatus status = EventStatus::Pending;
  std::string summary;
  std::string inputJson;   // redacted before persistence
  std::string outputJson;  // redacted before persistence
  std::optional<std::int64_t> durationMs;
  TrustLevel trustLevel = TrustLevel::Trusted;
};

}  // namespace od::core::events
