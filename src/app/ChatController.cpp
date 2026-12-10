#include "ChatController.hpp"

#include <algorithm>

#include <QPointer>

#include "od/core/providers/Context.hpp"
#include "od/core/tools/Untrusted.hpp"
#include "od/infra/db/ConversationRepository.hpp"

Q_DECLARE_METATYPE(std::vector<od::core::chat::SearchHit>)

namespace od::app {

using core::chat::ConversationSummary;
using core::chat::Message;
using core::chat::Role;
using infra::db::ConversationRepository;
using infra::db::Database;

namespace {

struct BranchData {
  std::vector<Message> branch;
  std::vector<std::vector<std::string>> siblings;
};

}  // namespace

ChatController::ChatController(infra::db::DbWriteQueue& writer, infra::db::DbReadPool& reader,
                               core::events::EventBus& bus, const core::util::IClock& clock,
                               core::util::UuidV7Generator& ids, QObject* parent)
    : QObject(parent), writer_(&writer), reader_(&reader), bus_(bus), clock_(clock), ids_(ids) {
  qRegisterMetaType<std::vector<core::chat::SearchHit>>();
}

void ChatController::loadConversations() {
  reader_->read([project = project_](Database& db) { return ConversationRepository::list(db, project); }, this,
                [this, scope = scopeSerial_](std::vector<ConversationSummary> list) {
                  if (scope == scopeSerial_) {
                    conversations_.reset(std::move(list), clock_.wallTimeUs());
                  }
                },
                [this](const std::string& e) { emit storageError(QString::fromStdString(e)); });
}

void ChatController::newChat() {
  current_.clear();
  ++loadGeneration_;
  messages_.reset({});
  emit currentConversationChanged(current_);
}

void ChatController::openConversation(const QString& id) {
  if (id == current_) {
    return;
  }
  current_ = id;
  messages_.reset({});
  emit currentConversationChanged(current_);
  reloadMessages();
}

void ChatController::reloadMessages() {
  const auto generation = ++loadGeneration_;
  const std::string id = current_.toStdString();
  // Make sure our own pending writes are visible to the reader first.
  reader_->read(
      // Runs on a pool thread and may outlive this controller: capture the writer, never `this`.
      [writer = writer_, id](Database& db) {
        writer->flush();
        BranchData d;
        d.branch = ConversationRepository::activeBranch(db, id);
        for (const auto& m : d.branch) {
          d.siblings.push_back(ConversationRepository::siblings(db, m.id));
        }
        return d;
      },
      this,
      [this, generation](BranchData d) {
        if (generation != loadGeneration_) {
          return;
        }
        std::vector<ChatModel::Row> rows;
        for (std::size_t i = 0; i < d.branch.size(); ++i) {
          const auto& sib = d.siblings[i];
          const auto pos = std::find(sib.begin(), sib.end(), d.branch[i].id) - sib.begin();
          rows.push_back({d.branch[i], static_cast<int>(pos) + 1, static_cast<int>(sib.size())});
        }
        // The reply being streamed is not in the database yet; keep showing it.
        if (gen_ && QString::fromStdString(gen_->message.conversationId) == current_ &&
            std::none_of(rows.begin(), rows.end(),
                         [this](const ChatModel::Row& r) { return r.message.id == gen_->message.id; })) {
          rows.push_back({gen_->message, 1, 1});
        }
        messages_.reset(std::move(rows));
      },
      [this](const std::string& e) { emit storageError(QString::fromStdString(e)); });
}

std::optional<ConversationSummary> ChatController::summary(const std::string& id) const {
  for (const auto& c : conversations_.items()) {
    if (c.id == id) {
      return c;
    }
  }
  return std::nullopt;
}

void ChatController::touch(const std::string& conversationId, std::int64_t nowUs) {
  if (auto c = summary(conversationId)) {
    c->updatedUs = nowUs;
    conversations_.upsert(*c, nowUs);
  }
}

void ChatController::sendUserMessage(const QString& text) {
  const QString trimmed = text.trimmed();
  if (trimmed.isEmpty() || gen_) {
    return;
  }
  const std::int64_t now = clock_.wallTimeUs();
  if (current_.isEmpty()) {
    ConversationSummary c{ids_.next(), project_, core::chat::titleFromFirstMessage(trimmed.toStdString()),
                          now,         now,      false};
    writer_->post([c](Database& db) { ConversationRepository::create(db, c); });
    conversations_.upsert(c, now);
    current_ = QString::fromStdString(c.id);
    ++loadGeneration_;
    emit currentConversationChanged(current_);
  }
  std::optional<std::string> parent;
  if (!messages_.rows().empty()) {
    parent = messages_.rows().back().message.id;
  }
  appendMessage(parent, Role::User, trimmed);
  startGeneration();
}

void ChatController::setProvider(core::providers::IModelProvider* provider, std::string model) {
  provider_ = provider;
  model_ = std::move(model);
}

void ChatController::setTools(core::tools::ToolExecutor* executor, const core::tools::ToolRegistry* registry,
                              core::tools::ToolContext context) {
  executor_ = registry != nullptr ? executor : nullptr;
  registry_ = registry;
  toolContext_ = std::move(context);
}

void ChatController::setScope(Scope scope) {
  stopGeneration();  // the partial answer is saved where it belongs before the storage switches
  ++scopeSerial_;
  writer_ = scope.writer;
  reader_ = scope.reader;
  project_ = scope.projectId.empty() ? std::nullopt : std::optional<std::string>(scope.projectId);
  toolContext_ = std::move(scope.tools);
  toolFilter_ = std::move(scope.toolFilter);
  instructions_ = std::move(scope.instructions);
  conversations_.reset({}, clock_.wallTimeUs());
  newChat();
  loadConversations();
}

void ChatController::updateScope(core::tools::ToolContext tools,
                                 std::function<bool(const core::tools::ITool&)> toolFilter, std::string instructions) {
  toolContext_ = std::move(tools);
  toolFilter_ = std::move(toolFilter);
  instructions_ = std::move(instructions);
}

void ChatController::startGeneration() {
  if (gen_ || current_.isEmpty()) {
    return;
  }
  if (provider_ == nullptr) {
    emit generationError(tr("No model provider is configured. Open Settings to add one."));
    return;
  }
  namespace p = core::providers;
  std::vector<p::ChatMessage> history;
  for (const auto& row : messages_.rows()) {
    if (row.message.text.empty() || (row.message.role != Role::User && row.message.role != Role::Assistant)) {
      continue;
    }
    p::ChatMessage m;
    m.role = row.message.role;
    m.content.push_back(p::ContentBlock::textBlock(row.message.text));
    history.push_back(std::move(m));
  }
  if (history.empty()) {
    return;
  }
  const auto caps = provider_->capabilities(model_);
  std::size_t budget = options_.contextBudget > 0  ? options_.contextBudget
                       : caps.maxContextTokens > 0 ? static_cast<std::size_t>(caps.maxContextTokens)
                                                   : 32000U;
  const std::size_t reserve = options_.maxOutputTokens > 0 ? static_cast<std::size_t>(options_.maxOutputTokens)
                                                           : std::min<std::size_t>(budget / 4, 64000U);
  budget = budget > reserve ? budget - reserve : budget / 2;
  auto fit = p::fitToContext(std::move(history), options_.systemPrompt, budget);
  if (fit.droppedMessages > 0) {
    emit contextTruncated(static_cast<int>(fit.droppedMessages));
  }
  p::ModelRequest request;
  request.model = model_;
  request.system = instructions_.empty()           ? options_.systemPrompt
                   : options_.systemPrompt.empty() ? instructions_
                                                   : options_.systemPrompt + "\n\n" + instructions_;
  request.maxTokens = options_.maxOutputTokens;
  request.messages = std::move(fit.messages);
  if (executor_ != nullptr && caps.toolUse) {
    request.tools = toolFilter_ ? registry_->definitions(toolFilter_) : registry_->definitions();
    std::string rules(core::tools::securityRules());
    if (systemContext_) {
      if (const auto extra = systemContext_(); !extra.empty()) {
        rules += "\n" + extra;
      }
    }
    request.system = request.system.empty() ? rules : rules + "\n" + request.system;
  }

  const std::int64_t now = clock_.wallTimeUs();
  Generation g;
  g.provider = provider_;
  g.startedUs = now;
  g.message = Message{ids_.next(),
                      current_.toStdString(),
                      messages_.rows().back().message.id,
                      Role::Assistant,
                      std::string(),
                      now,
                      model_.empty() ? std::nullopt : std::optional<std::string>(model_)};
  g.serial = ++nextSerial_;
  g.request = std::move(request);
  messages_.append({g.message, 1, 1});
  gen_ = std::move(g);
  emit generatingChanged(true);
  streamRound();
}

void ChatController::streamRound() {
  gen_->round.clear();
  gen_->results.clear();
  gen_->nextTool = 0;
  gen_->runningTools = false;
  gen_->handle =
      gen_->provider->stream(gen_->request, this, [this](const core::providers::StreamEvent& e) { onStreamEvent(e); });
}

void ChatController::runNextTool() {
  namespace p = core::providers;
  auto& g = *gen_;
  while (g.nextTool < g.round.size() && g.round[g.nextTool].kind != p::ContentBlock::Kind::ToolUse) {
    ++g.nextTool;
  }
  if (g.nextTool >= g.round.size()) {
    p::ChatMessage assistant{core::chat::Role::Assistant, std::move(g.round)};
    p::ChatMessage results{core::chat::Role::User, std::move(g.results)};
    g.request.messages.push_back(std::move(assistant));
    g.request.messages.push_back(std::move(results));
    if (++g.rounds >= kMaxToolRounds) {
      emit generationError(tr("Stopped after %1 rounds of tool calls.").arg(kMaxToolRounds));
      finishGeneration(core::events::EventStatus::Error, "tool round limit");
      return;
    }
    streamRound();
    return;
  }
  const auto& use = g.round[g.nextTool];
  core::tools::ToolCall call;
  call.id = use.toolUseId;
  call.toolName = use.toolName;
  call.arguments = use.input.is_object() ? use.input : nlohmann::json::object();
  call.requestedByAgent = "chat";
  if (const auto* tool = registry_->find(use.toolName); toolFilter_ && (tool == nullptr || !toolFilter_(*tool))) {
    onToolDone(core::tools::ToolResult{false, "tool not available in this project: " + use.toolName,
                                       nlohmann::json::object(), false},
               false);
    return;
  }
  core::tools::ToolContext context = toolContext_;
  context.agentId = "chat";
  context.taskId = g.message.conversationId;
  g.runningTools = true;
  emit toolStarted(QString::fromStdString(use.toolName));
  executor_->run(std::move(call), std::move(context), isTainted(QString::fromStdString(g.message.conversationId)),
                 [self = QPointer<ChatController>(this), serial = g.serial](const core::tools::ToolResult& result,
                                                                            bool stopAgent) {
                   if (self && self->gen_ && self->gen_->serial == serial) {
                     self->onToolDone(result, stopAgent);
                   }
                 });
}

void ChatController::onToolDone(const core::tools::ToolResult& result, bool stopAgent) {
  namespace p = core::providers;
  auto& g = *gen_;
  const auto& use = g.round[g.nextTool];
  const QString conversation = QString::fromStdString(g.message.conversationId);
  if (result.untrusted) {
    tainted_.insert(conversation);
    if (const auto found = core::tools::injectionSignals(result.text); !found.empty()) {
      core::events::ActivityEvent ev;
      ev.projectId = toolContext_.projectId;
      ev.agentId = "chat";
      ev.taskId = g.message.conversationId;
      ev.type = core::events::EventType::Error;
      ev.status = core::events::EventStatus::Ok;
      ev.trustLevel = core::events::TrustLevel::Untrusted;
      ev.summary = "Possible prompt injection in " + use.toolName + " output";
      ev.outputJson = nlohmann::json{{"signals", found}, {"tool_use_id", use.toolUseId}}.dump();
      bus_.publish(std::move(ev));
    }
  }
  p::ContentBlock block;
  block.kind = p::ContentBlock::Kind::ToolResult;
  block.toolUseId = use.toolUseId;
  block.isError = !result.ok;
  const auto* tool = registry_->find(use.toolName);
  block.text = core::tools::wrapAsData(tool != nullptr ? tool->source() + ":" + tool->name() : use.toolName,
                                       result.text, result.untrusted);
  g.results.push_back(std::move(block));
  g.runningTools = false;
  if (stopAgent) {
    finishGeneration(core::events::EventStatus::Cancelled, "denied and stopped by the user");
    return;
  }
  ++g.nextTool;
  runNextTool();
}

void ChatController::onStreamEvent(const core::providers::StreamEvent& e) {
  using Kind = core::providers::StreamEvent::Kind;
  if (!gen_) {
    return;
  }
  switch (e.kind) {
    case Kind::MessageStart:
      if (!e.model.empty()) {
        gen_->message.model = e.model;
      }
      break;
    case Kind::TextDelta:
      if (gen_->round.empty() || gen_->round.back().kind != core::providers::ContentBlock::Kind::Text) {
        gen_->round.push_back(core::providers::ContentBlock::textBlock(std::string()));
      }
      gen_->round.back().text += e.text;
      gen_->message.text += e.text;
      messages_.appendDelta(QString::fromStdString(gen_->message.id), QString::fromStdString(e.text));
      if (!gen_->gotText) {
        gen_->gotText = true;
        emit firstTokenReceived();
      }
      break;
    case Kind::Reasoning: {
      // Neutral marker only; reasoning content never reaches us (ADR-0003 point 6).
      core::events::ActivityEvent ev;
      ev.projectId = toolContext_.projectId;
      ev.type = core::events::EventType::ModelReasoned;
      ev.status = core::events::EventStatus::Ok;
      ev.summary = "Model reasoned";
      ev.durationMs = (clock_.wallTimeUs() - gen_->startedUs) / 1000;
      bus_.publish(std::move(ev));
      break;
    }
    case Kind::Usage:  // cumulative within a round; rounds add up
      gen_->usage.inputTokens = gen_->usageBefore.inputTokens + e.usage.inputTokens;
      gen_->usage.outputTokens = gen_->usageBefore.outputTokens + e.usage.outputTokens;
      break;
    case Kind::MessageEnd:
      if (e.stopReason == "tool_use" && executor_ != nullptr &&
          std::any_of(gen_->round.begin(), gen_->round.end(), [](const core::providers::ContentBlock& b) {
            return b.kind == core::providers::ContentBlock::Kind::ToolUse;
          })) {
        gen_->usageBefore = gen_->usage;
        if (!gen_->message.text.empty() && !gen_->message.text.ends_with('\n')) {
          gen_->message.text += "\n\n";  // the next round's text starts a new paragraph
          messages_.appendDelta(QString::fromStdString(gen_->message.id), QStringLiteral("\n\n"));
        }
        runNextTool();
        break;
      }
      if (e.stopReason == "refusal") {
        emit generationError(tr("The model declined to answer this request."));
      } else if (e.stopReason == "max_tokens") {
        emit generationError(tr("The answer was cut off at the output token limit."));
      }
      finishGeneration(core::events::EventStatus::Ok, e.stopReason);
      break;
    case Kind::Error: {
      QString message;
      if (e.errorCode == "auth") {
        message = tr("The provider rejected the API key. Check it in Settings.");
      } else if (e.errorCode == "rate_limit" || e.errorCode == "overloaded") {
        message = tr("The provider is busy (rate limit). Try again in a moment.");
      } else if (e.errorCode == "network" || e.errorCode == "timeout") {
        message = tr("Could not reach the provider: %1").arg(QString::fromStdString(e.text));
      } else {
        message = tr("The model request failed: %1").arg(QString::fromStdString(e.text));
      }
      emit generationError(message);
      finishGeneration(core::events::EventStatus::Error, e.errorCode + ": " + e.text);
      break;
    }
    case Kind::ToolUseStart:
    case Kind::ToolUseDelta:
      break;  // the parsed input arrives with ToolUseEnd
    case Kind::ToolUseEnd: {
      core::providers::ContentBlock b;
      b.kind = core::providers::ContentBlock::Kind::ToolUse;
      b.toolUseId = e.toolId;
      b.toolName = e.toolName;
      b.input = e.input.is_object() ? e.input : nlohmann::json::object();
      gen_->round.push_back(std::move(b));
      break;
    }
  }
}

void ChatController::stopGeneration() {
  if (!gen_) {
    return;
  }
  const bool tools = gen_->runningTools;
  gen_->provider->cancel(gen_->handle);
  finishGeneration(core::events::EventStatus::Cancelled, "stopped by user");
  if (tools && executor_ != nullptr) {
    executor_->cancelAll();  // after finishing, so the cancelled tool's answer is ignored; one chat runs at a time
  }
}

void ChatController::finishGeneration(core::events::EventStatus status, const std::string& detail) {
  Generation g = std::move(*gen_);
  gen_.reset();
  const std::int64_t now = clock_.wallTimeUs();
  const QString conversation = QString::fromStdString(g.message.conversationId);
  if (!g.message.text.empty()) {
    writer_->post([m = g.message](Database& db) { ConversationRepository::appendMessage(db, m); });
    touch(g.message.conversationId, now);
  }
  if (conversation == current_ &&
      (g.message.text.empty() || messages_.indexOf(QString::fromStdString(g.message.id)) < 0)) {
    reloadMessages();  // drop an empty placeholder, or show a reply that finished while we were elsewhere
  }

  core::events::ActivityEvent ev;
  ev.projectId = toolContext_.projectId;
  ev.type = core::events::EventType::Message;
  ev.status = status;
  ev.summary = "assistant message in " + g.message.conversationId;
  ev.durationMs = (now - g.startedUs) / 1000;
  ev.outputJson = nlohmann::json{
      {"model", g.message.model.value_or("")},
      {"input_tokens", g.usage.inputTokens},
      {"output_tokens", g.usage.outputTokens},
      {"detail",
       detail}}.dump();
  bus_.publish(std::move(ev));
  emit generatingChanged(false);
}

void ChatController::appendMessage(const std::optional<std::string>& parentId, Role role, const QString& text) {
  const std::int64_t now = clock_.wallTimeUs();
  Message m{ids_.next(), current_.toStdString(), parentId, role, text.toStdString(), now, std::nullopt};
  writer_->post([m](Database& db) { ConversationRepository::appendMessage(db, m); });
  messages_.append({m, 1, 1});
  touch(m.conversationId, now);

  core::events::ActivityEvent e;
  e.projectId = toolContext_.projectId;
  e.type = core::events::EventType::Message;
  e.status = core::events::EventStatus::Ok;
  e.summary = std::string(core::chat::toString(role)) + " message in " + m.conversationId;
  bus_.publish(std::move(e));
}

void ChatController::editAndResend(const QString& messageId, const QString& newText) {
  const int row = messages_.indexOf(messageId);
  if (row < 0 || newText.trimmed().isEmpty()) {
    return;
  }
  const Message original = messages_.rows()[static_cast<std::size_t>(row)].message;
  // Keep the path up to the edited message's parent, then add the edit as a sibling branch.
  std::vector<ChatModel::Row> kept(messages_.rows().begin(), messages_.rows().begin() + row);
  messages_.reset(std::move(kept));
  appendMessage(original.parentId, original.role, newText.trimmed());
  reloadMessages();  // refresh sibling counters ("2/2")
  if (original.role == Role::User) {
    startGeneration();
  }
}

void ChatController::switchBranch(const QString& messageId, int delta) {
  const std::string id = messageId.toStdString();
  const std::string conv = current_.toStdString();
  writer_->post([id, conv, delta](Database& db) {
    const auto sib = ConversationRepository::siblings(db, id);
    const auto it = std::find(sib.begin(), sib.end(), id);
    if (it == sib.end()) {
      return;
    }
    const auto pos = (it - sib.begin()) + delta;
    if (pos >= 0 && pos < static_cast<std::ptrdiff_t>(sib.size())) {
      ConversationRepository::selectBranch(db, conv, sib[static_cast<std::size_t>(pos)]);
    }
  });
  reloadMessages();
}

void ChatController::renameConversation(const QString& id, const QString& title) {
  const QString t = title.trimmed();
  auto c = summary(id.toStdString());
  if (t.isEmpty() || !c) {
    return;
  }
  const std::int64_t now = clock_.wallTimeUs();
  c->title = t.toStdString();
  conversations_.upsert(*c, now);
  writer_->post(
      [id = c->id, title = c->title, now](Database& db) { ConversationRepository::rename(db, id, title, now); });
}

void ChatController::setPinned(const QString& id, bool pinned) {
  auto c = summary(id.toStdString());
  if (!c) {
    return;
  }
  c->pinned = pinned;
  conversations_.upsert(*c, clock_.wallTimeUs());
  writer_->post([id = c->id, pinned](Database& db) { ConversationRepository::setPinned(db, id, pinned); });
}

void ChatController::deleteConversation(const QString& id) {
  if (gen_ && QString::fromStdString(gen_->message.conversationId) == id) {
    stopGeneration();
  }
  conversations_.remove(id, clock_.wallTimeUs());
  writer_->post([id = id.toStdString()](Database& db) { ConversationRepository::remove(db, id); });
  if (id == current_) {
    newChat();
  }
}

void ChatController::search(const QString& text) {
  const std::string q = text.toStdString();
  reader_->read(
      [writer = writer_, q](Database& db) {
        writer->flush();  // include messages sent a moment ago
        return ConversationRepository::search(db, q);
      },
      this, [this, text](std::vector<core::chat::SearchHit> hits) { emit searchResults(text, hits); },
      [this](const std::string& e) { emit storageError(QString::fromStdString(e)); });
}

}  // namespace od::app
