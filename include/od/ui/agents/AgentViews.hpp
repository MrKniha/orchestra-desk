#pragma once

#include <map>
#include <optional>
#include <vector>

#include <QAbstractTableModel>
#include <QDialog>
#include <QPointF>
#include <QSizeF>
#include <QString>
#include <QStringList>
#include <QWidget>

#include "od/core/agents/Agents.hpp"
#include "od/core/agents/Handoff.hpp"
#include "od/core/agents/TaskGraph.hpp"
#include "od/ui/mascot/Mascot.hpp"
#include "od/ui/theme/Theme.hpp"

class QComboBox;
class QLabel;
class QListWidget;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QStackedWidget;
class QTableView;
class QTabWidget;

namespace od::ui {

// What the agent views show of one agent (spec 5.9). The app fills it from its AgentManager.
struct AgentStateEntry {
  core::agents::AgentState state = core::agents::AgentState::Idle;
  QString reason;
  qint64 timeUs = 0;
};

struct AgentInfo {
  QString id;
  QString name;
  QString role;
  QString parentId;  // empty = the orchestrator started it
  QString parentName;
  QString model;
  QString taskId;
  QString taskTitle;
  QString handoffId;
  core::agents::AgentState state = core::agents::AgentState::Idle;
  qint64 createdUs = 0;
  core::agents::Usage usage;
  core::agents::Budget budget;
  core::agents::HandoffPrompt handoff;  // goal, tools, skills, MCP servers, permissions
  QString systemPrompt;
  QString instructions;
  QString lastError;
  QStringList outputs;  // results of its finished tasks, newest first
  std::vector<AgentStateEntry> history;
  bool tainted = false;
};

[[nodiscard]] QString stateText(core::agents::AgentState s);
[[nodiscard]] QString statusText(core::agents::TaskStatus s);
[[nodiscard]] QColor stateColor(core::agents::AgentState s, const DesignTokens& t);
[[nodiscard]] QColor statusColor(core::agents::TaskStatus s, const DesignTokens& t);
// The orchestrator's mascot pose in the graph follows the agents it runs.
[[nodiscard]] MascotState orchestratorState(const std::vector<AgentInfo>& agents, bool generating);

enum class EdgeKind { Spawn, Handoff, Message };
struct GraphEdge {
  QString from;  // "orchestrator" for the project chat
  QString to;
  EdgeKind kind = EdgeKind::Spawn;
};

// Simplified Sugiyama: layers by longest path from the roots over spawn/handoff edges, order inside a layer by the
// mean position of the parents (one barycentre pass), then centred. Back edges of a depth-first walk in node order
// are ignored, so a cycle still gets layers.
[[nodiscard]] std::map<QString, QPointF> layeredLayout(const QStringList& nodes, const std::vector<GraphEdge>& edges,
                                                       QSizeF cell);

// Spec 5.9.2: orchestrator -> subagents, nodes coloured by state, labelled edges, click opens the agent, wheel zooms,
// drag pans, double click or "0" fits.
class AgentGraphView final : public QWidget {
  Q_OBJECT

 public:
  static constexpr const char* kOrchestratorId = "orchestrator";

  explicit AgentGraphView(QWidget* parent = nullptr);
  void setTokens(const DesignTokens& tokens);
  void setGraph(std::vector<AgentInfo> agents, std::vector<GraphEdge> edges, MascotState orchestrator);
  void setSelected(const QString& agentId);
  void fit();
  [[nodiscard]] double zoom() const noexcept { return zoom_; }
  // Widget position of a node's centre (tests and accessibility).
  [[nodiscard]] std::optional<QPointF> nodeCenter(const QString& agentId) const;
  [[nodiscard]] QString agentAt(QPointF widgetPos) const;
  [[nodiscard]] QSize sizeHint() const override { return {560, 360}; }

 signals:
  void agentActivated(const QString& agentId);  // empty = the orchestrator

 protected:
  void paintEvent(QPaintEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void mouseDoubleClickEvent(QMouseEvent* event) override;
  void wheelEvent(QWheelEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;

 private:
  [[nodiscard]] QPointF toWidget(QPointF scene) const;
  [[nodiscard]] QPointF toScene(QPointF widget) const;

  DesignTokens tokens_;
  std::vector<AgentInfo> agents_;
  std::vector<GraphEdge> edges_;
  std::map<QString, QPointF> layout_;
  MascotState orchestrator_ = MascotState::Idle;
  QString selected_;
  double zoom_ = 1.0;
  QPointF pan_;
  QPointF pressPos_;
  QPointF pressPan_;
  bool dragging_ = false;
  bool userMoved_ = false;  // keep the user's zoom/pan across updates
};

// Spec 5.9.1: name, role, state, current task, duration, parent. Qt::UserRole is the agent id.
class AgentListModel final : public QAbstractTableModel {
  Q_OBJECT

 public:
  enum Column { Name, Role, State, Task, Duration, Parent, ColumnCount };
  using QAbstractTableModel::QAbstractTableModel;
  void setAgents(std::vector<AgentInfo> agents, qint64 nowUs);
  [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
  [[nodiscard]] int columnCount(const QModelIndex& parent = {}) const override;
  [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
  [[nodiscard]] QVariant headerData(int section, Qt::Orientation o, int role) const override;
  [[nodiscard]] int rowOf(const QString& agentId) const;

 private:
  std::vector<AgentInfo> agents_;
  qint64 nowUs_ = 0;
};

// The Agents tab: graph above, list below; both select the same agent.
class AgentsPage final : public QWidget {
  Q_OBJECT

 public:
  explicit AgentsPage(QWidget* parent = nullptr);
  [[nodiscard]] AgentGraphView* graph() const noexcept { return graph_; }
  [[nodiscard]] QTableView* list() const noexcept { return list_; }
  [[nodiscard]] AgentListModel* model() const noexcept { return model_; }

 signals:
  void agentActivated(const QString& agentId);

 private:
  AgentGraphView* graph_;
  QTableView* list_;
  AgentListModel* model_;
};

// One task on the board, with what the board shows beside it.
struct TaskInfo {
  core::agents::Task task;
  QString assigneeName;
  int blockedBy = 0;  // dependencies not done yet
};

// Spec 5.9.3 list view. Qt::UserRole is the task id.
class TaskTableModel final : public QAbstractTableModel {
  Q_OBJECT

 public:
  enum Column { Title, Priority, Assignee, Dependencies, Status, Time, Attempts, ColumnCount };
  using QAbstractTableModel::QAbstractTableModel;
  void setTasks(std::vector<TaskInfo> tasks, qint64 nowUs);
  [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
  [[nodiscard]] int columnCount(const QModelIndex& parent = {}) const override;
  [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
  [[nodiscard]] QVariant headerData(int section, Qt::Orientation o, int role) const override;
  [[nodiscard]] const std::vector<TaskInfo>& tasks() const noexcept { return tasks_; }

 private:
  std::vector<TaskInfo> tasks_;
  qint64 nowUs_ = 0;
};

// Spec 5.9.3: Kanban (a column per status) or list, with cancel and retry (input editable) for the selected task.
class TaskBoardView final : public QWidget {
  Q_OBJECT

 public:
  explicit TaskBoardView(QWidget* parent = nullptr);
  void setTasks(std::vector<TaskInfo> tasks, qint64 nowUs);
  void setKanban(bool kanban);
  [[nodiscard]] bool isKanban() const;
  [[nodiscard]] QString selectedTask() const { return selected_; }
  void selectTask(const QString& taskId);
  [[nodiscard]] QListWidget* column(core::agents::TaskStatus s) const;
  [[nodiscard]] QTableView* table() const noexcept { return table_; }
  [[nodiscard]] QPushButton* cancelButton() const noexcept { return cancel_; }
  [[nodiscard]] QPushButton* retryButton() const noexcept { return retry_; }
  // "P1 · title" and the details line of a Kanban card.
  [[nodiscard]] static QString cardText(const TaskInfo& t, qint64 nowUs);

 signals:
  void cancelRequested(const QString& taskId);
  void retryRequested(const QString& taskId);  // the app asks for the revised input
  void agentRequested(const QString& agentId);
  void taskSelected(const QString& taskId);

 private:
  void updateButtons();

  QPushButton* kanbanToggle_;
  QPushButton* listToggle_;
  QStackedWidget* stack_;
  std::map<core::agents::TaskStatus, QListWidget*> columns_;
  QTableView* table_;
  TaskTableModel* model_;
  QPushButton* cancel_;
  QPushButton* retry_;
  QPushButton* agent_;
  QString selected_;
};

// Spec 5.9.4/5: role, goal, full system prompt and instructions (read-only, copy), tools, skills, MCP servers,
// effective permissions with their source, state history, usage against the budget, outputs, errors and controls.
class AgentDetailPanel final : public QWidget {
  Q_OBJECT

 public:
  explicit AgentDetailPanel(QWidget* parent = nullptr);
  void setAgent(const std::optional<AgentInfo>& agent);
  [[nodiscard]] QString agentId() const { return id_; }
  [[nodiscard]] QPlainTextEdit* promptView() const noexcept { return prompt_; }
  [[nodiscard]] QLabel* permissionsLabel() const noexcept { return permissions_; }
  [[nodiscard]] QListWidget* historyList() const noexcept { return history_; }
  [[nodiscard]] QProgressBar* bar(const QString& dimension) const;  // tokens, tool_calls, time, output
  [[nodiscard]] QPushButton* button(const QString& action) const;   // pause, resume, cancel, retry, kill, handoff,
                                                                    // timeline, copy

 signals:
  void pauseRequested(const QString& agentId);
  void resumeRequested(const QString& agentId);
  void cancelRequested(const QString& agentId);
  void retryRequested(const QString& taskId);
  void killRequested(const QString& agentId);
  void handoffRequested(const QString& agentId);
  void timelineRequested(const QString& agentId);

 private:
  QString id_;
  QString taskId_;
  QLabel* title_;
  QLabel* state_;
  QLabel* goal_;
  QLabel* permissions_;
  QLabel* tools_;
  QLabel* error_;
  QPlainTextEdit* prompt_;
  QPlainTextEdit* outputs_;
  QListWidget* history_;
  std::map<QString, QProgressBar*> bars_;
  std::map<QString, QPushButton*> buttons_;
  QWidget* body_;
  QLabel* empty_;
};

// Spec 5.9.6: the whole handoff, read-only, with its diff against the template and its JSON.
class HandoffInspectDialog final : public QDialog {
  Q_OBJECT

 public:
  HandoffInspectDialog(const core::agents::HandoffPrompt& prompt, QWidget* parent = nullptr);
  [[nodiscard]] QPlainTextEdit* rendered() const noexcept { return rendered_; }
  [[nodiscard]] QPlainTextEdit* diff() const noexcept { return diff_; }

 private:
  QPlainTextEdit* rendered_;
  QPlainTextEdit* diff_;
};

// Spec 5.9.5 "run again with an edited input": the task's input as JSON; OK only when it parses.
class RetryTaskDialog final : public QDialog {
  Q_OBJECT

 public:
  RetryTaskDialog(const QString& title, const QString& inputJson, QWidget* parent = nullptr);
  [[nodiscard]] QString input() const;  // valid JSON
  [[nodiscard]] QPlainTextEdit* editor() const noexcept { return editor_; }
  [[nodiscard]] QPushButton* okButton() const noexcept { return ok_; }

 private:
  QPlainTextEdit* editor_;
  QLabel* error_;
  QPushButton* ok_;
};

}  // namespace od::ui
