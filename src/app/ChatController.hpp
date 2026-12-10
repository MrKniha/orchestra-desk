#pragma once

#include <optional>
#include <set>
#include <vector>

#include <QObject>
#include <QString>

#include "od/core/chat/Chat.hpp"
#include "od/core/events/EventBus.hpp"
#include "od/core/providers/Provider.hpp"
#include "od/core/tools/ToolExecutor.hpp"
#include "od/core/util/Clock.hpp"
#include "od/core/util/Uuid.hpp"
#include "od/infra/db/DbReadPool.hpp"
#include "od/infra/db/DbWriteQueue.hpp"

#include "ChatModels.hpp"

namespace od::app {

// Use cases for standalone chats: storage (M2) and streaming answers from the active provider (M3). Lives on the GUI
// thread; every DB access is asynchronous (writes via DbWriteQueue, reads via DbReadPool), and models update
// optimistically.
class ChatController final : public QObject {
  Q_OBJECT

 public:
  ChatController(infra::db::DbWriteQueue& writer, infra::db::DbReadPool& reader, core::events::EventBus& bus,
                 const core::util::IClock& clock, core::util::UuidV7Generator& ids, QObject* parent = nullptr);

  [[nodiscard]] ConversationListModel* conversations() noexcept { return &conversations_; }
  [[nodiscard]] ChatModel* messages() noexcept { return &messages_; }
  [[nodiscard]] const QString& currentConversation() const noexcept { return current_; }

  struct GenerationOptions {
    std::string systemPrompt;
    int maxOutputTokens = 0;        // 0 = provider default
    std::size_t contextBudget = 0;  // tokens; 0 = model context window
  };
  // nullptr = no provider configured. Does not affect a running generation.
  void setProvider(core::providers::IModelProvider* provider, std::string model);
  void setGenerationOptions(GenerationOptions options) { options_ = std::move(options); }
  [[nodiscard]] bool isGenerating() const noexcept { return gen_.has_value(); }

  // Where chats live (M7): standalone chats in app.db, or one project's chats in its project.db with its tools,
  // tool filter and instructions. Stops a running generation first. The writer and reader must outlive their use here.
  struct Scope {
    std::string projectId;  // empty = standalone chats
    infra::db::DbWriteQueue* writer = nullptr;
    infra::db::DbReadPool* reader = nullptr;
    core::tools::ToolContext tools;
    std::function<bool(const core::tools::ITool&)> toolFilter;  // empty = every tool
    std::string instructions;                                   // project instructions, after the system prompt
  };
  void setScope(Scope scope);
  // New project settings without leaving the open conversation (tools, tool filter and instructions only).
  void updateScope(core::tools::ToolContext tools, std::function<bool(const core::tools::ITool&)> toolFilter,
                   std::string instructions);
  [[nodiscard]] std::string projectId() const { return project_.value_or(std::string()); }

  // Tools offered to tool-capable models (M4). nullptr executor = no tools. The registry must outlive this object.
  void setTools(core::tools::ToolExecutor* executor, const core::tools::ToolRegistry* registry,
                core::tools::ToolContext context);
  // The conversation saw untrusted tool output, so risky actions always ask (spec 11.2 taint tracking).
  // Extra system text computed per request (the skills catalog, spec 7.3). GUI thread.
  void setSystemContext(std::function<std::string()> provider) { systemContext_ = std::move(provider); }
  [[nodiscard]] bool isTainted(const QString& conversationId) const { return tainted_.contains(conversationId); }
  static constexpr int kMaxToolRounds = 25;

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
  void stopGeneration();  // keeps the partial answer

 signals:
  void currentConversationChanged(const QString& id);
  void searchResults(const QString& query, const std::vector<od::core::chat::SearchHit>& hits);
  void storageError(const QString& message);
  void generatingChanged(bool generating);
  void firstTokenReceived();
  void generationError(const QString& message);
  void contextTruncated(int droppedMessages);
  void toolStarted(const QString& summary);

 private:
  void appendMessage(const std::optional<std::string>& parentId, core::chat::Role role, const QString& text);
  void reloadMessages();
  void startGeneration();
  void streamRound();
  void runNextTool();
  void onToolDone(const core::tools::ToolResult& result, bool stopAgent);
  void onStreamEvent(const core::providers::StreamEvent& e);
  void finishGeneration(core::events::EventStatus status, const std::string& detail);
  void touch(const std::string& conversationId, std::int64_t nowUs);
  [[nodiscard]] std::optional<core::chat::ConversationSummary> summary(const std::string& id) const;

  infra::db::DbWriteQueue* writer_;
  infra::db::DbReadPool* reader_;
  std::optional<std::string> project_;
  quint64 scopeSerial_ = 0;  // drops conversation lists read for a previous scope
  core::events::EventBus& bus_;
  const core::util::IClock& clock_;
  core::util::UuidV7Generator& ids_;
  ConversationListModel conversations_;
  ChatModel messages_;
  QString current_;
  quint64 loadGeneration_ = 0;  // drops results of superseded reads

  struct Generation {
    core::providers::IModelProvider* provider = nullptr;
    core::providers::StreamHandle handle = 0;
    core::chat::Message message;  // the assistant reply being streamed; persisted when it ends
    std::int64_t startedUs = 0;
    bool gotText = false;
    core::providers::Usage usage;
    // Tool use loop: the request is re-sent with the assistant's tool calls and their results appended. The tool
    // exchange lives only for this turn; shortcut: later turns see the final text only, persist tool blocks when
    // agents need them (M8).
    std::uint64_t serial = 0;
    core::providers::ModelRequest request;
    std::vector<core::providers::ContentBlock> round;  // assistant blocks of the running round
    std::vector<core::providers::ContentBlock> results;
    std::size_t nextTool = 0;
    int rounds = 0;
    bool runningTools = false;
    core::providers::Usage usageBefore;  // totals of finished rounds
  };
  core::providers::IModelProvider* provider_ = nullptr;
  std::string model_;
  GenerationOptions options_;
  std::optional<Generation> gen_;
  std::uint64_t nextSerial_ = 0;
  core::tools::ToolExecutor* executor_ = nullptr;
  const core::tools::ToolRegistry* registry_ = nullptr;
  core::tools::ToolContext toolContext_;
  std::set<QString> tainted_;  // shortcut: in memory only; a restart forgets taint, persist it with agent state (M8)
  std::function<bool(const core::tools::ITool&)> toolFilter_;
  std::string instructions_;
  std::function<std::string()> systemContext_;
};

}  // namespace od::app
