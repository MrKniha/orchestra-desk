#include "od/infra/db/ConversationRepository.hpp"

namespace od::infra::db {

using core::chat::ConversationSummary;
using core::chat::Message;

namespace {

ConversationSummary readSummary(const Statement& st) {
  ConversationSummary c;
  c.id = st.text(0);
  c.projectId = st.optText(1);
  c.title = st.text(2);
  c.createdUs = st.int64(3);
  c.updatedUs = st.int64(4);
  c.pinned = st.int64(5) != 0;
  return c;
}

constexpr std::string_view kSummaryCols = "id, project_id, title, created_us, updated_us, pinned";

}  // namespace

void ConversationRepository::create(Database& db, const ConversationSummary& c) {
  db.prepare("INSERT INTO conversations(id, project_id, title, created_us, updated_us, pinned) VALUES(?,?,?,?,?,?)")
      .bind(1, c.id)
      .bind(2, c.projectId)
      .bind(3, c.title)
      .bind(4, c.createdUs)
      .bind(5, c.updatedUs)
      .bind(6, std::int64_t{c.pinned ? 1 : 0})
      .run();
}

void ConversationRepository::rename(Database& db, const std::string& id, const std::string& title, std::int64_t nowUs) {
  db.prepare("UPDATE conversations SET title = ?, updated_us = ? WHERE id = ?")
      .bind(1, title)
      .bind(2, nowUs)
      .bind(3, id)
      .run();
}

void ConversationRepository::setPinned(Database& db, const std::string& id, bool pinned) {
  db.prepare("UPDATE conversations SET pinned = ? WHERE id = ?")
      .bind(1, std::int64_t{pinned ? 1 : 0})
      .bind(2, id)
      .run();
}

void ConversationRepository::remove(Database& db, const std::string& id) {
  db.prepare("DELETE FROM conversations WHERE id = ?").bind(1, id).run();
}

void ConversationRepository::appendMessage(Database& db, const Message& m) {
  db.prepare(
        "INSERT INTO messages(id, conversation_id, parent_id, role, text, created_us, model) VALUES(?,?,?,?,?,?,?)")
      .bind(1, m.id)
      .bind(2, m.conversationId)
      .bind(3, m.parentId)
      .bind(4, core::chat::toString(m.role))
      .bind(5, m.text)
      .bind(6, m.createdUs)
      .bind(7, m.model)
      .run();
  db.prepare("UPDATE conversations SET active_leaf_id = ?, updated_us = MAX(updated_us, ?) WHERE id = ?")
      .bind(1, m.id)
      .bind(2, m.createdUs)
      .bind(3, m.conversationId)
      .run();
}

std::vector<ConversationSummary> ConversationRepository::list(Database& db, const std::optional<std::string>& projectId,
                                                              int limit) {
  auto st = db.prepare(std::string("SELECT ") + std::string(kSummaryCols) +
                       " FROM conversations WHERE project_id IS ?1"
                       " ORDER BY pinned DESC, updated_us DESC LIMIT ?2");
  st.bind(1, projectId).bind(2, std::int64_t{limit});
  std::vector<ConversationSummary> out;
  while (st.step()) {
    out.push_back(readSummary(st));
  }
  return out;
}

std::optional<ConversationSummary> ConversationRepository::get(Database& db, const std::string& id) {
  auto st = db.prepare(std::string("SELECT ") + std::string(kSummaryCols) + " FROM conversations WHERE id = ?");
  st.bind(1, id);
  if (!st.step()) {
    return std::nullopt;
  }
  return readSummary(st);
}

std::vector<Message> ConversationRepository::activeBranch(Database& db, const std::string& conversationId) {
  auto st = db.prepare(
      "WITH RECURSIVE path(id, depth) AS ("
      "  SELECT active_leaf_id, 0 FROM conversations WHERE id = ?1 AND active_leaf_id IS NOT NULL"
      "  UNION ALL"
      "  SELECT m.parent_id, p.depth + 1 FROM messages m JOIN path p ON m.id = p.id WHERE m.parent_id IS NOT NULL)"
      " SELECT m.id, m.conversation_id, m.parent_id, m.role, m.text, m.created_us, m.model"
      " FROM path JOIN messages m ON m.id = path.id ORDER BY path.depth DESC");
  st.bind(1, conversationId);
  std::vector<Message> out;
  while (st.step()) {
    Message m;
    m.id = st.text(0);
    m.conversationId = st.text(1);
    m.parentId = st.optText(2);
    m.role = core::chat::roleFromString(st.text(3)).value_or(core::chat::Role::User);
    m.text = st.text(4);
    m.createdUs = st.int64(5);
    m.model = st.optText(6);
    out.push_back(std::move(m));
  }
  return out;
}

std::vector<std::string> ConversationRepository::siblings(Database& db, const std::string& messageId) {
  auto st = db.prepare(
      "SELECT s.id FROM messages m JOIN messages s"
      " ON s.conversation_id = m.conversation_id AND s.parent_id IS m.parent_id"
      " WHERE m.id = ? ORDER BY s.created_us, s.id");
  st.bind(1, messageId);
  std::vector<std::string> out;
  while (st.step()) {
    out.push_back(st.text(0));
  }
  return out;
}

void ConversationRepository::selectBranch(Database& db, const std::string& conversationId,
                                          const std::string& messageId) {
  std::string leaf = messageId;
  auto child = db.prepare("SELECT id FROM messages WHERE parent_id = ? ORDER BY created_us DESC, id DESC LIMIT 1");
  for (;;) {
    child.bind(1, leaf);
    if (!child.step()) {
      child.reset();
      break;
    }
    leaf = child.text(0);
    child.reset();
  }
  db.prepare("UPDATE conversations SET active_leaf_id = ? WHERE id = ?").bind(1, leaf).bind(2, conversationId).run();
}

std::vector<core::chat::SearchHit> ConversationRepository::search(Database& db, const std::string& userQuery,
                                                                  int limit) {
  const std::string q = core::chat::toFtsQuery(userQuery);
  std::vector<core::chat::SearchHit> out;
  if (q.empty()) {
    return out;
  }
  auto st = db.prepare(
      "SELECT c.id, c.title, NULL, c.title FROM conversations_fts f JOIN conversations c ON c.rowid = f.rowid"
      " WHERE conversations_fts MATCH ?1"
      " UNION ALL "
      "SELECT * FROM (SELECT c.id, c.title, m.id, snippet(messages_fts, 0, '[', ']', '…', 12)"
      " FROM messages_fts JOIN messages m ON m.rowid = messages_fts.rowid"
      " JOIN conversations c ON c.id = m.conversation_id"
      " WHERE messages_fts MATCH ?1 ORDER BY bm25(messages_fts))"
      " LIMIT ?2");
  st.bind(1, q).bind(2, std::int64_t{limit});
  while (st.step()) {
    out.push_back({st.text(0), st.text(1), st.optText(2), st.text(3)});
  }
  return out;
}

}  // namespace od::infra::db
