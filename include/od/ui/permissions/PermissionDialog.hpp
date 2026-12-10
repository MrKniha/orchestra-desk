#pragma once

#include <deque>
#include <functional>
#include <map>

#include <QDialog>
#include <QPointer>
#include <QStringList>

#include "od/core/tools/ToolExecutor.hpp"

class QLabel;
class QPushButton;

namespace od::ui {

// Spec 5.10: one permission request. Deny is the default button, so Enter and Escape never approve.
class PermissionDialog final : public QDialog {
  Q_OBJECT

 public:
  PermissionDialog(const core::tools::PermissionPrompt& prompt, QWidget* parent = nullptr);

  void setQueued(int waiting);  // other requests waiting behind this one
  [[nodiscard]] QPushButton* button(core::tools::PromptAnswer answer) const;

 signals:
  void answered(od::core::tools::PromptAnswer answer);

 private:
  void choose(core::tools::PromptAnswer answer);

  QLabel* queued_ = nullptr;
  std::map<core::tools::PromptAnswer, QPushButton*> buttons_;
  bool done_ = false;
};

// Queues requests and shows them one at a time with QDialog::open(), so the rest of the UI keeps working.
class PermissionPrompter final : public QObject, public core::tools::IPermissionPrompter {
  Q_OBJECT

 public:
  explicit PermissionPrompter(QWidget* window);
  ~PermissionPrompter() override;

  void ask(const core::tools::PermissionPrompt& prompt, std::function<void(core::tools::PromptAnswer)> answer) override;
  void cancelAll() override;
  void cancel(const std::string& promptId) override;
  void setTimeoutSec(int seconds) { timeoutSec_ = seconds; }  // 0 = never (spec 5.10.5)

  [[nodiscard]] int pending() const;
  [[nodiscard]] PermissionDialog* currentDialog() const { return dialog_; }
  // One line per waiting request (the shown one first), for the project overview card (spec 5.8).
  [[nodiscard]] QStringList pendingSummaries() const;

 signals:
  void pendingChanged(int count);

 private:
  struct Item {
    core::tools::PermissionPrompt prompt;
    std::function<void(core::tools::PromptAnswer)> answer;
  };
  void showNext();
  void finishCurrent(core::tools::PromptAnswer answer);

  QPointer<QWidget> window_;
  std::deque<Item> queue_;
  std::function<void(core::tools::PromptAnswer)> current_;
  QPointer<PermissionDialog> dialog_;
  QString currentSummary_;
  std::string currentId_;
  int timeoutSec_ = 0;
};

}  // namespace od::ui
