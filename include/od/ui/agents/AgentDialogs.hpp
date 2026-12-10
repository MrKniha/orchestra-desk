#pragma once

#include <QDialog>
#include <QStringList>

#include "od/core/agents/Handoff.hpp"

class QLabel;
class QPlainTextEdit;
class QComboBox;
class QTabWidget;

namespace od::ui {

// Spec 10.2: preview of a handoff before a new agent starts. Shows the structured fields and the rendered prompt;
// the user approves, approves an edited version (JSON), or rejects. Non-modal; answers exactly once.
class HandoffPreviewDialog final : public QDialog {
  Q_OBJECT

 public:
  HandoffPreviewDialog(const core::agents::HandoffPrompt& prompt, const QString& rendered, QWidget* parent = nullptr);

  [[nodiscard]] QPlainTextEdit* editor() const noexcept { return editor_; }
  // For tests and the kill switch: answers as if the user pressed the button.
  void approve();
  void approveEdited();
  void rejectHandoff();

 signals:
  void approved();
  void approvedWithEdits(const od::core::agents::HandoffPrompt& edited);
  void rejected();

 protected:
  void closeEvent(QCloseEvent* event) override;

 private:
  void finish();

  core::agents::HandoffPrompt prompt_;
  QPlainTextEdit* editor_ = nullptr;
  QLabel* error_ = nullptr;
  bool done_ = false;
};

// user.ask (spec 9.3): the orchestrator asks the user. Options are offered in an editable list.
class UserQuestionDialog final : public QDialog {
  Q_OBJECT

 public:
  UserQuestionDialog(const QString& question, const QStringList& options, QWidget* parent = nullptr);
  [[nodiscard]] QComboBox* answerBox() const noexcept { return answer_; }
  void answerWith(const QString& text);  // tests

 signals:
  void answered(const QString& answer);  // empty = no answer

 private:
  QComboBox* answer_ = nullptr;
  bool done_ = false;
};

}  // namespace od::ui
