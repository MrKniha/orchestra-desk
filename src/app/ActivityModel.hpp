#pragma once

#include <deque>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

#include <QAbstractListModel>

#include "od/core/events/EventBus.hpp"
#include "od/infra/db/DbReadPool.hpp"
#include "od/infra/db/DbWriteQueue.hpp"
#include "od/ui/activity/ActivityPanel.hpp"

namespace od::app {

// Activity Timeline rows (spec 5.7), newest first. History loads lazily in pages from the database (fetchMore);
// live events from the bus are inserted at the top.
class ActivityModel final : public QAbstractListModel {
  Q_OBJECT

 public:
  enum Roles {
    TypeRole = ui::ActivityTypeRole,
    StatusRole = ui::ActivityStatusRole,
    SummaryRole = ui::ActivitySummaryRole,
    TimeRole = ui::ActivityTimeRole,
    DurationRole = ui::ActivityDurationRole,
    AgentRole = ui::ActivityAgentRole,
    TaskRole = ui::ActivityTaskRole,
    InputRole = ui::ActivityInputRole,
    OutputRole = ui::ActivityOutputRole,
    UntrustedRole = ui::ActivityUntrustedRole,
  };

  ActivityModel(infra::db::DbReadPool& reader, infra::db::DbWriteQueue& writer, core::events::EventBus& bus,
                std::string projectId = "global", int pageSize = 200, QObject* parent = nullptr);

  [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
  [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
  [[nodiscard]] QHash<int, QByteArray> roleNames() const override;
  [[nodiscard]] bool canFetchMore(const QModelIndex& parent) const override;
  void fetchMore(const QModelIndex& parent) override;

  [[nodiscard]] const core::events::ActivityEvent& eventAt(int row) const {
    return rows_.at(static_cast<std::size_t>(row));
  }
  [[nodiscard]] bool loading() const noexcept { return loading_; }

 signals:
  void pageLoaded();

 private:
  void onPublished(const core::events::ActivityEvent& e);
  void onPage(std::vector<core::events::ActivityEvent> page);

  infra::db::DbReadPool& reader_;
  infra::db::DbWriteQueue& writer_;
  std::string projectId_;
  int pageSize_;
  std::deque<core::events::ActivityEvent> rows_;  // O(1) at both ends
  std::unordered_set<std::string> ids_;           // live events and DB pages overlap at the start
  std::optional<std::int64_t> oldestSeq_;
  bool loading_ = false;
  bool exhausted_ = false;
};

}  // namespace od::app
