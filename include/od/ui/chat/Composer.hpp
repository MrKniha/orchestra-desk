#pragma once

#include <QPlainTextEdit>
#include <QWidget>

class QPushButton;

namespace od::ui {

// Multi-line input that grows with its content up to 40 % of the window (spec 5.4).
// Enter sends, Shift+Enter inserts a newline, Esc asks to stop generation.
class ComposerEdit final : public QPlainTextEdit {
  Q_OBJECT

 public:
  explicit ComposerEdit(QWidget* parent = nullptr);

 signals:
  void submitRequested();
  void stopRequested();

 protected:
  void keyPressEvent(QKeyEvent* event) override;
};

class Composer final : public QWidget {
  Q_OBJECT

 public:
  explicit Composer(QWidget* parent = nullptr);

  [[nodiscard]] ComposerEdit* editor() const noexcept { return edit_; }
  [[nodiscard]] QPushButton* sendButton() const noexcept { return send_; }
  void setText(const QString& text);
  void setEditing(const QString& messageId);  // next submit edits this message
  [[nodiscard]] const QString& editingMessage() const noexcept { return editing_; }
  // While an answer streams the button becomes "Stop" and Enter does not send (typing stays possible).
  void setGenerating(bool generating);
  [[nodiscard]] bool isGenerating() const noexcept { return generating_; }

 signals:
  void sendRequested(const QString& text);
  void editSubmitted(const QString& messageId, const QString& text);
  void stopRequested();
  void typingChanged(bool typing);

 private:
  void submit();
  void updateHeight();

  ComposerEdit* edit_;
  QPushButton* send_;
  QString editing_;
  bool generating_ = false;
};

}  // namespace od::ui
