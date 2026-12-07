#pragma once

#include <optional>
#include <string>
#include <vector>

#include "od/core/chat/Chat.hpp"
#include "od/infra/db/Database.hpp"

namespace od::infra::db {

// SQL for conversations/messages. Stateless: callers pass the connection of their own thread.
class ConversationRepository {
 public:
  static void create(Database& db, const core::chat::ConversationSummary& c);
  static void rename(Database& db, const std::string& id, const std::string& title, std::int64_t nowUs);
  static void setPinned(Database& db, const std::string& id, bool pinned);
  static void remove(Database& db, const std::string& id);  // cascades to messages

  // Appends a message and makes it the active leaf of its conversation.
  static void appendMessage(Database& db, const core::chat::Message& m);

  // Standalone chats when projectId is empty.
  [[nodiscard]] static std::vector<core::chat::ConversationSummary> list(Database& db,
                                                                         const std::optional<std::string>& projectId,
                                                                         int limit = 500);
  [[nodiscard]] static std::optional<core::chat::ConversationSummary> get(Database& db, const std::string& id);

  // Root-to-leaf path of the active branch.
  [[nodiscard]] static std::vector<core::chat::Message> activeBranch(Database& db, const std::string& conversationId);
  // Children of the same parent, oldest first (for the "1/3" branch switcher).
  [[nodiscard]] static std::vector<std::string> siblings(Database& db, const std::string& messageId);
  // Makes the branch through messageId active, continuing down to its newest descendant.
  static void selectBranch(Database& db, const std::string& conversationId, const std::string& messageId);

  [[nodiscard]] static std::vector<core::chat::SearchHit> search(Database& db, const std::string& userQuery,
                                                                 int limit = 50);
};

}  // namespace od::infra::db
