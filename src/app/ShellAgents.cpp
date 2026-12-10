// Multi-agent orchestration in the shell (spec 9.3, 10.2, 11.5): handoff previews, user.ask, the project's kill
// switch, and keeping each open project's AgentManager connected to the window.
#include <map>
#include <memory>

#include <QPointer>
#include <QPushButton>

#include "od/ui/MainWindow.hpp"
#include "od/ui/agents/AgentDialogs.hpp"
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
}

void Shell::attachAgents(AgentManager& manager) {
  manager.setApprover(approver_.get());
  manager.setAsker(asker_.get());
  connect(&manager, &AgentManager::agentChanged, this, &Shell::scheduleOverview, Qt::UniqueConnection);
  connect(&manager, &AgentManager::taskChanged, this, &Shell::scheduleOverview, Qt::UniqueConnection);
  connect(&manager, &AgentManager::planChanged, this, &Shell::scheduleOverview, Qt::UniqueConnection);
  connect(&manager, &AgentManager::killed, this, &Shell::scheduleOverview, Qt::UniqueConnection);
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
