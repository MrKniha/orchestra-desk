#include "ActivityModel.hpp"

#include "od/infra/db/ActivityRepository.hpp"

namespace od::app {

using core::events::ActivityEvent;

ActivityModel::ActivityModel(infra::db::DbReadPool& reader, infra::db::DbWriteQueue& writer,
                             core::events::EventBus& bus, std::string projectId, int pageSize, QObject* parent)
    : QAbstractListModel(parent),
      reader_(reader),
      writer_(writer),
      projectId_(std::move(projectId)),
      pageSize_(pageSize) {
  connect(&bus, &core::events::EventBus::published, this, &ActivityModel::onPublished);
}

int ActivityModel::rowCount(const QModelIndex& parent) const {
  return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

QVariant ActivityModel::data(const QModelIndex& index, int role) const {
  if (!index.isValid() || index.row() >= rowCount()) {
    return {};
  }
  const ActivityEvent& e = rows_[static_cast<std::size_t>(index.row())];
  const auto qs = [](std::string_view s) { return QString::fromUtf8(s.data(), static_cast<qsizetype>(s.size())); };
  switch (role) {
    case Qt::DisplayRole:
    case SummaryRole:
      return qs(e.summary);
    case Qt::ToolTipRole:
      return qs(e.summary).toHtmlEscaped();
    case TypeRole:
      return qs(core::events::toString(e.type));
    case StatusRole:
      return qs(core::events::toString(e.status));
    case TimeRole:
      return QVariant::fromValue<qint64>(e.wallTimeUs);
    case DurationRole:
      return e.durationMs ? QVariant::fromValue<qint64>(*e.durationMs) : QVariant();
    case AgentRole:
      return qs(e.agentId.value_or(""));
    case TaskRole:
      return qs(e.taskId.value_or(""));
    case InputRole:
      return qs(e.inputJson);
    case OutputRole:
      return qs(e.outputJson);
    case UntrustedRole:
      return e.trustLevel == core::events::TrustLevel::Untrusted;
    default:
      return {};
  }
}

QHash<int, QByteArray> ActivityModel::roleNames() const {
  return {{TypeRole, "type"},         {StatusRole, "status"},      {SummaryRole, "summary"}, {TimeRole, "time"},
          {DurationRole, "duration"}, {AgentRole, "agent"},        {TaskRole, "task"},       {InputRole, "input"},
          {OutputRole, "output"},     {UntrustedRole, "untrusted"}};
}

bool ActivityModel::canFetchMore(const QModelIndex& parent) const {
  return !parent.isValid() && !exhausted_ && !loading_;
}

void ActivityModel::fetchMore(const QModelIndex& parent) {
  if (!canFetchMore(parent)) {
    return;
  }
  loading_ = true;
  infra::db::ActivityPageQuery q;
  q.projectId = projectId_;
  q.beforeSeq = oldestSeq_;
  q.limit = pageSize_;
  reader_.read(
      // Pool thread; may outlive this model: capture the writer, never `this`.
      [&writer = writer_, q](infra::db::Database& db) {
        if (!q.beforeSeq) {
          writer.flush();  // the first page includes events published a moment ago
        }
        return infra::db::ActivityRepository::page(db, q);
      },
      this, [this](std::vector<ActivityEvent> page) { onPage(std::move(page)); },
      [this](const std::string&) {
        loading_ = false;
        exhausted_ = true;
      });
}

void ActivityModel::onPage(std::vector<ActivityEvent> page) {
  loading_ = false;
  if (static_cast<int>(page.size()) < pageSize_) {
    exhausted_ = true;
  }
  if (!page.empty()) {
    oldestSeq_ = page.back().seq;
  }
  std::vector<ActivityEvent> fresh;
  for (auto& e : page) {
    if (ids_.insert(e.id).second) {
      fresh.push_back(std::move(e));
    }
  }
  if (!fresh.empty()) {
    const int first = rowCount();
    beginInsertRows({}, first, first + static_cast<int>(fresh.size()) - 1);
    rows_.insert(rows_.end(), std::make_move_iterator(fresh.begin()), std::make_move_iterator(fresh.end()));
    endInsertRows();
  }
  emit pageLoaded();
}

void ActivityModel::onPublished(const ActivityEvent& e) {
  if (e.projectId != projectId_ || !ids_.insert(e.id).second) {
    return;
  }
  beginInsertRows({}, 0, 0);
  rows_.push_front(e);
  endInsertRows();
}

}  // namespace od::app
