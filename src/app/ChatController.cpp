#include "ChatController.hpp"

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
    : QObject(parent), writer_(writer), reader_(reader), bus_(bus), clock_(clock), ids_(ids) {
  qRegisterMetaType<std::vector<core::chat::SearchHit>>();
}

void ChatController::loadConversations() {
  reader_.read(
      [](Database& db) { return ConversationRepository::list(db, std::nullopt); }, this,
      [this](std::vector<ConversationSummary> list) { conversations_.reset(std::move(list), clock_.wallTimeUs()); },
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
  reader_.read(
      [this, id](Database& db) {
        writer_.flush();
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
  if (trimmed.isEmpty()) {
    return;
  }
  const std::int64_t now = clock_.wallTimeUs();
  if (current_.isEmpty()) {
    ConversationSummary c{ids_.next(), std::nullopt, core::chat::titleFromFirstMessage(trimmed.toStdString()),
                          now,         now,          false};
    writer_.post([c](Database& db) { ConversationRepository::create(db, c); });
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
}

void ChatController::appendMessage(const std::optional<std::string>& parentId, Role role, const QString& text) {
  const std::int64_t now = clock_.wallTimeUs();
  Message m{ids_.next(), current_.toStdString(), parentId, role, text.toStdString(), now, std::nullopt};
  writer_.post([m](Database& db) { ConversationRepository::appendMessage(db, m); });
  messages_.append({m, 1, 1});
  touch(m.conversationId, now);

  core::events::ActivityEvent e;
  e.projectId = "global";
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
}

void ChatController::switchBranch(const QString& messageId, int delta) {
  const std::string id = messageId.toStdString();
  const std::string conv = current_.toStdString();
  writer_.post([id, conv, delta](Database& db) {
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
  writer_.post(
      [id = c->id, title = c->title, now](Database& db) { ConversationRepository::rename(db, id, title, now); });
}

void ChatController::setPinned(const QString& id, bool pinned) {
  auto c = summary(id.toStdString());
  if (!c) {
    return;
  }
  c->pinned = pinned;
  conversations_.upsert(*c, clock_.wallTimeUs());
  writer_.post([id = c->id, pinned](Database& db) { ConversationRepository::setPinned(db, id, pinned); });
}

void ChatController::deleteConversation(const QString& id) {
  conversations_.remove(id, clock_.wallTimeUs());
  writer_.post([id = id.toStdString()](Database& db) { ConversationRepository::remove(db, id); });
  if (id == current_) {
    newChat();
  }
}

void ChatController::search(const QString& text) {
  const std::string q = text.toStdString();
  reader_.read(
      [this, q](Database& db) {
        writer_.flush();  // include messages sent a moment ago
        return ConversationRepository::search(db, q);
      },
      this, [this, text](std::vector<core::chat::SearchHit> hits) { emit searchResults(text, hits); },
      [this](const std::string& e) { emit storageError(QString::fromStdString(e)); });
}

}  // namespace od::app
