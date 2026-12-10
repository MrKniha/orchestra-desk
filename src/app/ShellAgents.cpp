// Multi-agent orchestration in the shell (spec 5.9, 9.3, 10.2, 11.5): handoff previews, user.ask, the project's kill
// switch, the agent graph, list, task board and agent detail, and the mascot's state.
#include <map>
#include <memory>
#include <set>

#include <QPointer>
#include <QPushButton>
#include <QTableView>
#include <QTimer>

#include "od/ui/MainWindow.hpp"
#include "od/ui/activity/ActivityPanel.hpp"
#include "od/ui/agents/AgentDialogs.hpp"
#include "od/ui/agents/AgentViews.hpp"
#include "od/ui/projects/ProjectPages.hpp"

#include "AgentManager.hpp"
#include "AppContext.hpp"
#include "ChatController.hpp"
#include "ProviderService.hpp"
#include "Shell.hpp"

namespace od::app {
namespace {

// Each answer is delivered once; a dialog closed by the kill switch answers "reject".
template <typename T>
std::function<void(T)> once(std::function<void(T)> f) {
  auto shared = std::make_shared<std::function<void(T)>>(std::move(f));
  return [shared](T value) {
    if (*shared) {
      auto call = std::move(*shared);
      *shared = nullptr;
      call(std::move(value));
    }
  };
}

class DialogApprover final : public IHandoffApprover {
 public:
  explicit DialogApprover(QWidget* window) : window_(window) {}
  ~DialogApprover() override {
    auto open = std::move(open_);
    for (auto& [id, dialog] : open) {
      if (dialog) dialog->rejectHandoff();
    }
  }

  void review(const core::agents::HandoffPrompt& prompt, const std::string& rendered,
              std::function<void(HandoffDecision)> done) override {
    auto answer = once<HandoffDecision>(std::move(done));
    auto* dialog = new ui::HandoffPreviewDialog(prompt, QString::fromStdString(rendered), window_);
    open_[prompt.id] = dialog;
    const auto id = prompt.id;
    QObject::connect(dialog, &ui::HandoffPreviewDialog::approved, dialog, [this, id, answer] {
      open_.erase(id);
      HandoffDecision d;
      d.kind = HandoffDecision::Kind::Approve;
      answer(d);
    });
    QObject::connect(dialog, &ui::HandoffPreviewDialog::approvedWithEdits, dialog,
                     [this, id, answer](const core::agents::HandoffPrompt& edited) {
                       open_.erase(id);
                       HandoffDecision d;
                       d.kind = HandoffDecision::Kind::Edit;
                       d.edited = edited;
                       answer(d);
                     });
    QObject::connect(dialog, &ui::HandoffPreviewDialog::rejected, dialog, [this, id, answer] {
      open_.erase(id);
      answer(HandoffDecision{});
    });
    dialog->show();
  }

  void cancel(const std::string& handoffId) override {
    if (const auto it = open_.find(handoffId); it != open_.end() && it->second) {
      it->second->rejectHandoff();
    }
  }

 private:
  QPointer<QWidget> window_;
  std::map<std::string, QPointer<ui::HandoffPreviewDialog>> open_;
};

class DialogAsker final : public IUserAsker {
 public:
  explicit DialogAsker(QWidget* window) : window_(window) {}
  ~DialogAsker() override {
    auto open = std::move(open_);
    for (auto& [id, dialog] : open) {
      if (dialog) dialog->answerWith({});
    }
  }

  void ask(const std::string& id, const std::string& question, const std::vector<std::string>& options,
           std::function<void(std::string)> done) override {
    QStringList opts;
    for (const auto& o : options) opts << QString::fromStdString(o);
    auto answer = once<std::string>(std::move(done));
    auto* dialog = new ui::UserQuestionDialog(QString::fromStdString(question), opts, window_);
    open_[id] = dialog;
    QObject::connect(dialog, &ui::UserQuestionDialog::answered, dialog, [this, id, answer](const QString& text) {
      open_.erase(id);
      answer(text.toStdString());
    });
    dialog->show();
  }

  void cancel(const std::string& id) override {
    if (const auto it = open_.find(id); it != open_.end() && it->second) {
      it->second->answerWith({});
    }
  }

 private:
  QPointer<QWidget> window_;
  std::map<std::string, QPointer<ui::UserQuestionDialog>> open_;
};

QString q(const std::string& s) {
  return QString::fromStdString(s);
}

}  // namespace

void Shell::wireAgents() {
  approver_ = std::make_unique<DialogApprover>(window_.get());
  asker_ = std::make_unique<DialogAsker>(window_.get());
  // shortcut: every agent uses the active provider; per-model routing needs a model -> provider map (M10).
  context_.setAgentModels([this](const std::string& /*model*/) { return providers_->activeProvider(); },
                          [this] { return providers_->activeModel(); });
  auto* page = window_->overviewPage();
  connect(page, &ui::ProjectOverviewPage::killRequested, this, [this] {
    if (!active_) return;
    if (auto* m = context_.agentManager(active_->info.id)) {
      chat_->stopGeneration();
      m->killProject("user");
      window_->showNotice(tr("Kill switch: every agent of this project was stopped."));
    }
    refreshOverview();
  });
  connect(page, &ui::ProjectOverviewPage::resumeRequested, this, [this] {
    if (!active_) return;
    if (auto* m = context_.agentManager(active_->info.id)) m->resumeScheduler();
    refreshOverview();
  });

  agentViewsTimer_ = new QTimer(this);
  agentViewsTimer_->setSingleShot(true);
  agentViewsTimer_->setInterval(100);
  connect(agentViewsTimer_, &QTimer::timeout, this, &Shell::refreshAgentViews);
  // Durations tick while agents run.
  auto* tick = new QTimer(this);
  tick->setInterval(1000);
  connect(tick, &QTimer::timeout, this, [this] {
    if (active_ && mascot_.agentsRunning > 0) scheduleAgentViews();
  });
  tick->start();

  // Controls act as the user; the manager audits each one (spec 17.6 point 26).
  const auto manager = [this]() -> AgentManager* {
    return active_ ? context_.agentManager(active_->info.id) : nullptr;
  };
  const auto report = [this](const std::string& error) {
    if (!error.empty()) window_->showNotice(q(error));
    scheduleAgentViews();
  };
  auto* agents = window_->agentsPage();
  connect(agents, &ui::AgentsPage::agentActivated, this, &Shell::selectAgent);
  auto* detail = window_->agentDetail();
  connect(detail, &ui::AgentDetailPanel::pauseRequested, this, [manager, report](const QString& id) {
    if (auto* m = manager()) report(m->pause(id.toStdString(), "user"));
  });
  connect(detail, &ui::AgentDetailPanel::resumeRequested, this, [manager, report](const QString& id) {
    if (auto* m = manager()) report(m->resume(id.toStdString(), "user"));
  });
  connect(detail, &ui::AgentDetailPanel::cancelRequested, this, [manager, report](const QString& id) {
    if (auto* m = manager()) report(m->cancel(id.toStdString(), "user"));
  });
  connect(detail, &ui::AgentDetailPanel::killRequested, this, [this, manager](const QString& id) {
    if (auto* m = manager()) {
      m->killAgent(id.toStdString(), "user");
      window_->showNotice(tr("Kill switch: the agent and its subagents were stopped."));
      scheduleAgentViews();
    }
  });
  connect(detail, &ui::AgentDetailPanel::retryRequested, this, &Shell::retryTaskFromUi);
  connect(detail, &ui::AgentDetailPanel::handoffRequested, this, &Shell::showHandoff);
  connect(detail, &ui::AgentDetailPanel::timelineRequested, this, [this](const QString& id) {
    window_->activityPanel()->setSelection(id, {});
    window_->activityPanel()->setScope(ui::ActivityPanel::SelectedAgent);
    window_->rightPanel()->show();
    window_->rightPanel()->setCurrentWidget(window_->activityPanel());
  });
  auto* board = window_->taskBoard();
  connect(board, &ui::TaskBoardView::cancelRequested, this, [manager, report](const QString& id) {
    if (auto* m = manager()) report(m->cancelTask(id.toStdString(), "user"));
  });
  connect(board, &ui::TaskBoardView::retryRequested, this, &Shell::retryTaskFromUi);
  connect(board, &ui::TaskBoardView::agentRequested, this, &Shell::selectAgent);
  connect(board, &ui::TaskBoardView::taskSelected, this,
          [this](const QString& id) { window_->activityPanel()->setSelection(selectedAgent_, id); });
  connect(window_.get(), &ui::MainWindow::projectTabChanged, this, [this](int tab) {
    if (tab == ui::MainWindow::AgentsTab || tab == ui::MainWindow::TasksTab) scheduleAgentViews();
  });
}

void Shell::scheduleAgentViews() {
  if (agentViewsTimer_ != nullptr && !agentViewsTimer_->isActive()) agentViewsTimer_->start();
}

void Shell::selectAgent(const QString& agentId) {
  selectedAgent_ = agentId;
  window_->agentsPage()->graph()->setSelected(
      agentId.isEmpty() ? QString::fromLatin1(ui::AgentGraphView::kOrchestratorId) : agentId);
  auto* list = window_->agentsPage()->list();
  const int row = window_->agentsPage()->model()->rowOf(agentId);
  if (row >= 0) {
    list->selectRow(row);
  } else {
    list->clearSelection();
  }
  window_->activityPanel()->setSelection(agentId, window_->taskBoard()->selectedTask());
  refreshAgentViews();
  if (!agentId.isEmpty()) window_->showAgentDetail();
}

void Shell::refreshAgentViews() {
  AgentManager* m = active_ ? context_.agentManager(active_->info.id) : nullptr;
  const qint64 now = context_.clock().wallTimeUs();
  std::vector<ui::AgentInfo> infos;
  std::vector<ui::GraphEdge> edges;
  std::vector<ui::TaskInfo> tasks;
  if (m != nullptr) {
    const auto views = m->agents();
    std::map<std::string, std::string> names;
    for (const auto& v : views) names[v.id] = v.name;
    const auto& graph = m->tasks();
    for (const auto& v : views) {
      ui::AgentInfo a;
      a.id = q(v.id);
      a.name = q(v.name);
      a.role = q(v.role);
      a.parentId = q(v.parentId);
      if (const auto it = names.find(v.parentId); it != names.end()) a.parentName = q(it->second);
      a.model = q(v.model);
      a.taskId = q(v.taskId);
      if (const auto* t = graph.find(v.taskId)) a.taskTitle = q(t->title);
      a.handoffId = q(v.handoffId);
      a.state = v.state;
      a.createdUs = v.createdUs;
      a.usage = v.usage;
      a.budget = v.budget;
      a.handoff = v.handoff;
      a.systemPrompt = q(v.systemPrompt);
      a.instructions = q(v.instructions);
      a.lastError = q(v.lastError);
      a.tainted = v.tainted;
      for (const auto& h : v.history) a.history.push_back({h.state, q(h.reason), h.timeUs});
      const auto all = graph.all();
      for (auto it = all.rbegin(); it != all.rend(); ++it) {
        const auto* t = *it;
        if (t->assignee == v.id && t->status == core::agents::TaskStatus::Done && t->output.contains("text")) {
          a.outputs << q(t->title) + QStringLiteral(":\n") + q(t->output.value("text", std::string()));
        }
      }
      edges.push_back({v.parentId.empty() ? QString::fromLatin1(ui::AgentGraphView::kOrchestratorId) : a.parentId, a.id,
                       v.handoffId.empty() ? ui::EdgeKind::Spawn : ui::EdgeKind::Handoff});
      infos.push_back(std::move(a));
    }
    // One message edge per direction between two participants; the user is not on the graph.
    std::set<std::pair<std::string, std::string>> seen;
    for (const auto& msg : m->messages()) {
      const auto node = [&](const std::string& id) -> std::string {
        return id == kOrchestrator || id == "chat" ? std::string(ui::AgentGraphView::kOrchestratorId) : id;
      };
      const std::string from = node(msg.from);
      const std::string to = node(msg.to);
      const auto known = [&](const std::string& id) {
        return id == ui::AgentGraphView::kOrchestratorId || names.contains(id);
      };
      if (from == to || !known(from) || !known(to) || !seen.insert({from, to}).second) continue;
      edges.push_back({q(from), q(to), ui::EdgeKind::Message});
    }
    for (const auto* t : graph.all()) {
      ui::TaskInfo info;
      info.task = *t;
      if (const auto it = names.find(t->assignee); it != names.end()) info.assigneeName = q(it->second);
      for (const auto& d : t->dependsOn) {
        const auto* dep = graph.find(d);
        if (dep == nullptr || dep->status != core::agents::TaskStatus::Done) ++info.blockedBy;
      }
      tasks.push_back(std::move(info));
    }
  }
  std::optional<ui::AgentInfo> selected;
  for (const auto& a : infos) {
    if (a.id == selectedAgent_) selected = a;
  }
  const auto orchestrator = ui::orchestratorState(infos, chat_->isGenerating());
  auto* page = window_->agentsPage();
  page->model()->setAgents(infos, now);
  if (const int row = page->model()->rowOf(selectedAgent_); row >= 0) page->list()->selectRow(row);
  page->graph()->setGraph(std::move(infos), std::move(edges), orchestrator);
  window_->taskBoard()->setTasks(std::move(tasks), now);
  window_->agentDetail()->setAgent(selected);
  if (m != nullptr) {
    window_->setAgentStatus(static_cast<int>(m->activeAgents()), active_->info.limits.maxAgents,
                            static_cast<int>(m->runningTasks()));
  } else {
    window_->setAgentStatus(0, 0, 0);
  }
  int runningEverywhere = 0;
  for (auto* other : context_.agentManagers()) {
    for (const auto& v : other->agents()) {
      if (v.state == core::agents::AgentState::Running || v.state == core::agents::AgentState::Planning) {
        ++runningEverywhere;
      }
    }
  }
  if (mascot_.agentsRunning != runningEverywhere) {
    mascot_.agentsRunning = runningEverywhere;
    updateMascot();
  }
}

void Shell::retryTaskFromUi(const QString& taskId) {
  AgentManager* m = active_ ? context_.agentManager(active_->info.id) : nullptr;
  if (m == nullptr) return;
  const auto* t = m->tasks().find(taskId.toStdString());
  if (t == nullptr) return;
  auto* dialog = new ui::RetryTaskDialog(q(t->title), q(t->input.dump(2)), window_.get());
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  const QPointer<ui::RetryTaskDialog> guard(dialog);
  connect(dialog, &QDialog::accepted, this, [this, guard, taskId] {
    AgentManager* mgr = active_ ? context_.agentManager(active_->info.id) : nullptr;
    if (mgr == nullptr || !guard) return;
    const auto* task = mgr->tasks().find(taskId.toStdString());
    if (task == nullptr) return;
    const auto input = nlohmann::json::parse(guard->input().toStdString(), nullptr, false);
    std::optional<nlohmann::json> revised;
    if (!input.is_discarded() && input != task->input) revised = input;
    const std::string error = mgr->retryTask(taskId.toStdString(), revised, "user");
    if (!error.empty()) window_->showNotice(q(error));
    scheduleAgentViews();
  });
  dialog->open();
}

void Shell::showHandoff(const QString& agentId) {
  AgentManager* m = active_ ? context_.agentManager(active_->info.id) : nullptr;
  if (m == nullptr) return;
  const auto view = m->agent(agentId.toStdString());
  if (!view || view->handoff.role.empty()) return;
  auto* dialog = new ui::HandoffInspectDialog(view->handoff, window_.get());
  dialog->show();
}

void Shell::updateMascot() {
  window_->setAssistantState(ui::mascotStateFor(mascot_));
  mascot_.succeeded = false;  // success is shown once; the animator returns to idle by itself
}

void Shell::attachAgents(AgentManager& manager) {
  manager.setApprover(approver_.get());
  manager.setAsker(asker_.get());
  connect(&manager, &AgentManager::agentChanged, this, &Shell::scheduleOverview, Qt::UniqueConnection);
  connect(&manager, &AgentManager::taskChanged, this, &Shell::scheduleOverview, Qt::UniqueConnection);
  connect(&manager, &AgentManager::planChanged, this, &Shell::scheduleOverview, Qt::UniqueConnection);
  connect(&manager, &AgentManager::killed, this, &Shell::scheduleOverview, Qt::UniqueConnection);
  for (const auto& signal : {&AgentManager::agentChanged, &AgentManager::taskChanged}) {
    connect(&manager, signal, this, &Shell::scheduleAgentViews, Qt::UniqueConnection);
  }
  connect(&manager, &AgentManager::messagePosted, this, &Shell::scheduleAgentViews, Qt::UniqueConnection);
  connect(&manager, &AgentManager::killed, this, &Shell::scheduleAgentViews, Qt::UniqueConnection);
  scheduleAgentViews();
}

void Shell::detachAgents() {
  for (auto* m : context_.agentManagers()) {
    m->setApprover(nullptr);
    m->setAsker(nullptr);
    disconnect(m, nullptr, this, nullptr);
  }
  asker_.reset();
  approver_.reset();
}

}  // namespace od::app
