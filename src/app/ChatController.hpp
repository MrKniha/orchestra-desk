#pragma once

#include <optional>
#include <vector>

#include <QObject>
#include <QString>

#include "od/core/chat/Chat.hpp"
#include "od/core/events/EventBus.hpp"
#include "od/core/util/Clock.hpp"
#include "od/core/util/Uuid.hpp"
#include "od/infra/db/DbReadPool.hpp"
#include "od/infra/db/DbWriteQueue.hpp"

#include "ChatModels.hpp"

namespace od::app {

// Use cases for standalone chats (M2, no AI yet). Lives on the GUI thread; every DB access is
// asynchronous (writes via DbWriteQueue, reads via DbReadPool), and models update optimistically.
class ChatController final : public QObject {
  Q_OBJECT

 public:
  ChatController(infra::db::DbWriteQueue& writer, infra::db::DbReadPool& reader, core::events::EventBus& bus,
                 const core::util::IClock& clock, core::util::UuidV7Generator& ids, QObject* parent = nullptr);

  [[nodiscard]] ConversationListModel* conversations() noexcept { return &conversations_; }
  [[nodiscard]] ChatModel* messages() noexcept { return &messages_; }
  [[nodiscard]] const QString& currentConversation() const noexcept { return current_; }

 public slots:
  void loadConversations();
  void newChat();  // empty state; the conversation is created with the first message
  void openConversation(const QString& id);
  void sendUserMessage(const QString& text);
  void editAndResend(const QString& messageId, const QString& newText);
  void switchBranch(const QString& messageId, int delta);  // delta -1 / +1 among siblings
  void renameConversation(const QString& id, const QString& title);
  void setPinned(const QString& id, bool pinned);
  void deleteConversation(const QString& id);
  void search(const QString& text);

 signals:
  void currentConversationChanged(const QString& id);
  void searchResults(const QString& query, const std::vector<od::core::chat::SearchHit>& hits);
  void storageError(const QString& message);

 private:
  void appendMessage(const std::optional<std::string>& parentId, core::chat::Role role, const QString& text);
  void reloadMessages();
  void touch(const std::string& conversationId, std::int64_t nowUs);
  [[nodiscard]] std::optional<core::chat::ConversationSummary> summary(const std::string& id) const;

  infra::db::DbWriteQueue& writer_;
  infra::db::DbReadPool& reader_;
  core::events::EventBus& bus_;
  const core::util::IClock& clock_;
  core::util::UuidV7Generator& ids_;
  ConversationListModel conversations_;
  ChatModel messages_;
  QString current_;
  quint64 loadGeneration_ = 0;  // drops results of superseded reads
};

}  // namespace od::app
