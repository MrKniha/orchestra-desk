#include "ChatModels.hpp"

#include <algorithm>

namespace od::app {

using core::chat::ConversationSummary;
using core::chat::TimeGroup;

// ---- ChatModel ----

ChatModel::ChatModel(QObject* parent) : QAbstractListModel(parent) {
  flushTimer_.setSingleShot(true);
  flushTimer_.setInterval(16);
  connect(&flushTimer_, &QTimer::timeout, this, &ChatModel::flushDeltas);
}

int ChatModel::rowCount(const QModelIndex& parent) const {
  return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

QVariant ChatModel::data(const QModelIndex& index, int role) const {
  if (!index.isValid() || index.row() >= rowCount()) {
    return {};
  }
  const Row& r = rows_[static_cast<std::size_t>(index.row())];
  switch (role) {
    case IdRole:
      return QString::fromStdString(r.message.id);
    case RoleRole:
      return QString::fromUtf8(core::chat::toString(r.message.role).data());
    case Qt::DisplayRole:
    case TextRole:
      return QString::fromStdString(r.message.text);
    case Qt::AccessibleTextRole:
      return (r.message.role == core::chat::Role::User ? tr("You: ") : tr("Assistant: ")) +
             QString::fromStdString(r.message.text);
    case CreatedRole:
      return QVariant::fromValue<qint64>(r.message.createdUs);
    case SiblingIndexRole:
      return r.siblingIndex;
    case SiblingCountRole:
      return r.siblingCount;
    default:
      return {};
  }
}

QHash<int, QByteArray> ChatModel::roleNames() const {
  return {{IdRole, "id"},
          {RoleRole, "role"},
          {TextRole, "text"},
          {CreatedRole, "created"},
          {SiblingIndexRole, "siblingIndex"},
          {SiblingCountRole, "siblingCount"}};
}

void ChatModel::reset(std::vector<Row> rows) {
  beginResetModel();
  rows_ = std::move(rows);
  dirtyRows_.clear();
  endResetModel();
}

void ChatModel::append(Row row) {
  const int n = rowCount();
  beginInsertRows({}, n, n);
  rows_.push_back(std::move(row));
  endInsertRows();
}

int ChatModel::indexOf(const QString& messageId) const {
  const std::string id = messageId.toStdString();
  for (std::size_t i = 0; i < rows_.size(); ++i) {
    if (rows_[i].message.id == id) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

void ChatModel::appendDelta(const QString& messageId, const QString& delta) {
  const int row = indexOf(messageId);
  if (row < 0) {
    return;
  }
  rows_[static_cast<std::size_t>(row)].message.text += delta.toStdString();
  if (std::find(dirtyRows_.begin(), dirtyRows_.end(), row) == dirtyRows_.end()) {
    dirtyRows_.push_back(row);
  }
  if (!flushTimer_.isActive()) {
    flushTimer_.start();
  }
}

void ChatModel::flushDeltas() {
  for (const int row : dirtyRows_) {
    if (row < rowCount()) {
      emit dataChanged(index(row), index(row), {TextRole, Qt::DisplayRole});
    }
  }
  dirtyRows_.clear();
}

// ---- ConversationListModel ----

ConversationListModel::ConversationListModel(QObject* parent) : QAbstractListModel(parent) {}

QString ConversationListModel::groupTitle(TimeGroup g) {
  switch (g) {
    case TimeGroup::Pinned:
      return tr("Pinned");
    case TimeGroup::Today:
      return tr("Today");
    case TimeGroup::Yesterday:
      return tr("Yesterday");
    case TimeGroup::Last7Days:
      return tr("Previous 7 days");
    case TimeGroup::Older:
      return tr("Older");
  }
  return {};
}

int ConversationListModel::rowCount(const QModelIndex& parent) const {
  return parent.isValid() ? 0 : static_cast<int>(entries_.size());
}

QVariant ConversationListModel::data(const QModelIndex& index, int role) const {
  if (!index.isValid() || index.row() >= rowCount()) {
    return {};
  }
  const Entry& e = entries_[static_cast<std::size_t>(index.row())];
  if (e.header) {
    switch (role) {
      case Qt::DisplayRole:
      case Qt::AccessibleTextRole:
        return groupTitle(e.group);
      case IsHeaderRole:
        return true;
      default:
        return {};
    }
  }
  const ConversationSummary& c = items_[static_cast<std::size_t>(e.item)];
  switch (role) {
    case Qt::DisplayRole:
    case Qt::ToolTipRole:
    case Qt::AccessibleTextRole:
      return QString::fromStdString(c.title);
    case IdRole:
      return QString::fromStdString(c.id);
    case IsHeaderRole:
      return false;
    case PinnedRole:
      return c.pinned;
    case UpdatedRole:
      return QVariant::fromValue<qint64>(c.updatedUs);
    default:
      return {};
  }
}

Qt::ItemFlags ConversationListModel::flags(const QModelIndex& index) const {
  if (!index.isValid()) {
    return Qt::NoItemFlags;
  }
  return entries_[static_cast<std::size_t>(index.row())].header ? Qt::ItemIsEnabled
                                                                : Qt::ItemIsEnabled | Qt::ItemIsSelectable;
}

void ConversationListModel::rebuild(std::int64_t nowUs) {
  std::stable_sort(items_.begin(), items_.end(), [](const auto& a, const auto& b) {
    return a.pinned != b.pinned ? a.pinned : a.updatedUs > b.updatedUs;
  });
  entries_.clear();
  std::optional<TimeGroup> current;
  for (std::size_t i = 0; i < items_.size(); ++i) {
    const TimeGroup g = core::chat::timeGroupFor(items_[i], nowUs);
    if (g != current) {
      entries_.push_back({true, g, -1});
      current = g;
    }
    entries_.push_back({false, g, static_cast<int>(i)});
  }
}

void ConversationListModel::reset(std::vector<ConversationSummary> items, std::int64_t nowUs) {
  beginResetModel();
  items_ = std::move(items);
  rebuild(nowUs);
  endResetModel();
}

void ConversationListModel::upsert(const ConversationSummary& item, std::int64_t nowUs) {
  beginResetModel();
  auto it = std::find_if(items_.begin(), items_.end(), [&](const auto& c) { return c.id == item.id; });
  if (it == items_.end()) {
    items_.push_back(item);
  } else {
    *it = item;
  }
  rebuild(nowUs);
  endResetModel();
}

void ConversationListModel::remove(const QString& id, std::int64_t nowUs) {
  beginResetModel();
  const std::string key = id.toStdString();
  std::erase_if(items_, [&](const auto& c) { return c.id == key; });
  rebuild(nowUs);
  endResetModel();
}

QModelIndex ConversationListModel::indexOfId(const QString& id) const {
  const std::string key = id.toStdString();
  for (std::size_t r = 0; r < entries_.size(); ++r) {
    if (!entries_[r].header && items_[static_cast<std::size_t>(entries_[r].item)].id == key) {
      return index(static_cast<int>(r));
    }
  }
  return {};
}

}  // namespace od::app
