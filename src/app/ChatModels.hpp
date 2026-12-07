#pragma once

#include <vector>

#include <QAbstractListModel>
#include <QTimer>

#include "od/core/chat/Chat.hpp"

namespace od::app {

// Messages of the active branch (spec 5.3). Streaming deltas are coalesced so the view
// re-lays out at most once per frame (16 ms, spec 5.3.3).
class ChatModel final : public QAbstractListModel {
  Q_OBJECT

 public:
  enum Roles {
    IdRole = Qt::UserRole + 1,
    RoleRole,  // "user" / "assistant" / ...
    TextRole,
    CreatedRole,
    SiblingIndexRole,  // 1-based
    SiblingCountRole,
  };

  struct Row {
    core::chat::Message message;
    int siblingIndex = 1;
    int siblingCount = 1;
  };

  explicit ChatModel(QObject* parent = nullptr);

  [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
  [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
  [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

  void reset(std::vector<Row> rows);
  void append(Row row);
  void appendDelta(const QString& messageId, const QString& delta);
  [[nodiscard]] const std::vector<Row>& rows() const noexcept { return rows_; }
  [[nodiscard]] int indexOf(const QString& messageId) const;

 private:
  void flushDeltas();

  std::vector<Row> rows_;
  std::vector<int> dirtyRows_;
  QTimer flushTimer_;
};

// Sidebar chats grouped by time with header rows (spec 5.2.5).
class ConversationListModel final : public QAbstractListModel {
  Q_OBJECT

 public:
  enum Roles {
    IdRole = Qt::UserRole + 1,
    IsHeaderRole,
    PinnedRole,
    UpdatedRole,
  };

  explicit ConversationListModel(QObject* parent = nullptr);

  [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
  [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
  [[nodiscard]] Qt::ItemFlags flags(const QModelIndex& index) const override;

  void reset(std::vector<core::chat::ConversationSummary> items, std::int64_t nowUs);
  void upsert(const core::chat::ConversationSummary& item, std::int64_t nowUs);
  void remove(const QString& id, std::int64_t nowUs);
  [[nodiscard]] const std::vector<core::chat::ConversationSummary>& items() const noexcept { return items_; }
  [[nodiscard]] QModelIndex indexOfId(const QString& id) const;

  [[nodiscard]] static QString groupTitle(core::chat::TimeGroup g);

 private:
  struct Entry {
    bool header;
    core::chat::TimeGroup group;
    int item;  // index into items_, -1 for headers
  };
  void rebuild(std::int64_t nowUs);

  std::vector<core::chat::ConversationSummary> items_;
  std::vector<Entry> entries_;
};

}  // namespace od::app
