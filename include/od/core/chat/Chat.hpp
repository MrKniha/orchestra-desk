#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace od::core::chat {

enum class Role : std::uint8_t { User, Assistant, System, Tool };

[[nodiscard]] std::string_view toString(Role role) noexcept;
[[nodiscard]] std::optional<Role> roleFromString(std::string_view text) noexcept;

// One node of a conversation tree. Editing a message creates a sibling, which starts a new branch.
// Provider reasoning ("thinking") is never part of a Message (spec 5.7.3, 6.3).
struct Message {
  std::string id;  // UUIDv7
  std::string conversationId;
  std::optional<std::string> parentId;
  Role role = Role::User;
  std::string text;  // Markdown
  std::int64_t createdUs = 0;
  std::optional<std::string> model;
};

struct ConversationSummary {
  std::string id;
  std::optional<std::string> projectId;
  std::string title;
  std::int64_t createdUs = 0;
  std::int64_t updatedUs = 0;
  bool pinned = false;
};

struct SearchHit {
  std::string conversationId;
  std::string conversationTitle;
  std::optional<std::string> messageId;  // empty when the title matched
  std::string snippet;                   // plain text, match wrapped in [ ]
};

// Sidebar time buckets (spec 5.2.5).
enum class TimeGroup : std::uint8_t { Pinned, Today, Yesterday, Last7Days, Older };

// Buckets by local calendar day; pinned wins over time.
[[nodiscard]] TimeGroup timeGroupFor(const ConversationSummary& c, std::int64_t nowUs);

// Title for a new conversation from its first user message: first line, trimmed, max 60 chars.
[[nodiscard]] std::string titleFromFirstMessage(std::string_view text);

// Turns free text into a safe FTS5 query: each word quoted and prefix-matched, ANDed.
// Returns empty when the input has no searchable characters.
[[nodiscard]] std::string toFtsQuery(std::string_view userInput);

}  // namespace od::core::chat
