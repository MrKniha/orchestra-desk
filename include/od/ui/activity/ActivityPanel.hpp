#pragma once

#include <QSortFilterProxyModel>
#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QListView;
class QPlainTextEdit;
class QPushButton;

namespace od::ui {

// Roles an Activity Timeline model provides (spec 5.7). Qt::DisplayRole is the summary.
enum ActivityRole {
  ActivityTypeRole = Qt::UserRole + 1,  // "tool_call", "file_change", ...
  ActivityStatusRole,                   // "ok", "error", ...
  ActivitySummaryRole,
  ActivityTimeRole,      // wall clock, microseconds (qint64)
  ActivityDurationRole,  // ms, or invalid
  ActivityAgentRole,
  ActivityTaskRole,
  ActivityInputRole,  // JSON text
  ActivityOutputRole,
  ActivityUntrustedRole,  // bool
};

// Filters by type, status and text over the loaded rows. More history loads as the list scrolls.
class ActivityFilter final : public QSortFilterProxyModel {
  Q_OBJECT

 public:
  using QSortFilterProxyModel::QSortFilterProxyModel;
  void setType(const QString& type);
  void setStatus(const QString& status);
  void setText(const QString& text);
  void setAgent(const QString& agentId);  // empty = every agent
  void setTask(const QString& taskId);    // empty = every task

 protected:
  [[nodiscard]] bool filterAcceptsRow(int sourceRow, const QModelIndex& sourceParent) const override;

 private:
  QString type_;
  QString status_;
  QString text_;
  QString agent_;
  QString task_;
};

// The Activity tab: list, filters, details of the selected event (formatted JSON, diff for file changes) and a
// "Resume live" button while the user looks at history.
class ActivityPanel final : public QWidget {
  Q_OBJECT

 public:
  explicit ActivityPanel(QWidget* parent = nullptr);

  void setModel(QAbstractItemModel* model);
  [[nodiscard]] QListView* list() const noexcept { return list_; }
  [[nodiscard]] ActivityFilter* filter() const noexcept { return filter_; }
  [[nodiscard]] QPlainTextEdit* details() const noexcept { return details_; }
  [[nodiscard]] QPlainTextEdit* diff() const noexcept { return diff_; }
  [[nodiscard]] QPushButton* resumeLiveButton() const noexcept { return live_; }
  [[nodiscard]] QComboBox* scopeBox() const noexcept { return scope_; }

  // Spec 5.7.4 scope: the agent and task selected elsewhere; the scope box decides which one filters.
  enum Scope { WholeProject = 0, SelectedAgent, SelectedTask };
  void setSelection(const QString& agentId, const QString& taskId);
  void setScope(Scope scope);

  // Text shown for an event in the detail pane (public for tests).
  [[nodiscard]] static QString formatDetails(const QModelIndex& index);
  [[nodiscard]] static QString diffOf(const QModelIndex& index);

 private:
  void showDetails(const QModelIndex& index);

  ActivityFilter* filter_ = nullptr;
  QComboBox* type_ = nullptr;
  QComboBox* status_ = nullptr;
  QComboBox* scope_ = nullptr;
  QString selectedAgent_;
  QString selectedTask_;
  void applyScope();
  QLineEdit* search_ = nullptr;
  QListView* list_ = nullptr;
  QPlainTextEdit* details_ = nullptr;
  QPlainTextEdit* diff_ = nullptr;
  QPushButton* live_ = nullptr;
};

}  // namespace od::ui
