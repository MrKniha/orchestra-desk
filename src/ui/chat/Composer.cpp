#include "od/ui/chat/Composer.hpp"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QPushButton>
#include <QTextBlock>

namespace od::ui {

ComposerEdit::ComposerEdit(QWidget* parent) : QPlainTextEdit(parent) {
  setObjectName(QStringLiteral("ComposerEdit"));
  setAccessibleName(tr("Message"));
  setAccessibleDescription(tr("Enter sends, Shift+Enter adds a new line"));
  setPlaceholderText(tr("Write a message…"));
  setTabChangesFocus(true);
  setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
}

void ComposerEdit::keyPressEvent(QKeyEvent* event) {
  const bool enter = event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter;
  if (enter && !(event->modifiers() & Qt::ShiftModifier)) {
    emit submitRequested();
    return;
  }
  if (event->key() == Qt::Key_Escape) {
    emit stopRequested();
    return;
  }
  QPlainTextEdit::keyPressEvent(event);
}

Composer::Composer(QWidget* parent) : QWidget(parent), edit_(new ComposerEdit(this)), send_(new QPushButton(this)) {
  setObjectName(QStringLiteral("Composer"));
  auto* layout = new QHBoxLayout(this);
  layout->setContentsMargins(12, 6, 12, 12);
  send_->setObjectName(QStringLiteral("PrimaryButton"));
  send_->setText(QStringLiteral("▶"));
  send_->setAccessibleName(tr("Send"));
  send_->setToolTip(tr("Send (Enter)"));
  send_->setEnabled(false);
  layout->addWidget(edit_, 1);
  layout->addWidget(send_, 0, Qt::AlignBottom);

  connect(edit_, &ComposerEdit::submitRequested, this, &Composer::submit);
  connect(edit_, &ComposerEdit::stopRequested, this, &Composer::stopRequested);
  connect(send_, &QPushButton::clicked, this, [this] {
    if (generating_) {
      emit stopRequested();
    } else {
      submit();
    }
  });
  connect(edit_, &QPlainTextEdit::textChanged, this, [this] {
    const bool has = !edit_->toPlainText().trimmed().isEmpty();
    send_->setEnabled(has || generating_);
    emit typingChanged(has);
    updateHeight();
  });
  updateHeight();
}

void Composer::setText(const QString& text) {
  edit_->setPlainText(text);
  edit_->moveCursor(QTextCursor::End);
  edit_->setFocus();
}

void Composer::setEditing(const QString& messageId) {
  editing_ = messageId;
}

void Composer::setGenerating(bool generating) {
  generating_ = generating;
  send_->setText(generating ? QStringLiteral("■") : QStringLiteral("▶"));
  send_->setAccessibleName(generating ? tr("Stop") : tr("Send"));
  send_->setToolTip(generating ? tr("Stop generating (Esc)") : tr("Send (Enter)"));
  send_->setEnabled(generating || !edit_->toPlainText().trimmed().isEmpty());
}

void Composer::submit() {
  const QString text = edit_->toPlainText();
  if (text.trimmed().isEmpty() || generating_) {
    return;
  }
  if (editing_.isEmpty()) {
    emit sendRequested(text);
  } else {
    emit editSubmitted(std::exchange(editing_, QString()), text);
  }
  edit_->clear();
}

void Composer::updateHeight() {
  const QFontMetrics fm(edit_->font());
  int lines = 0;
  for (QTextBlock b = edit_->document()->firstBlock(); b.isValid(); b = b.next()) {
    lines += std::max(1, b.layout() != nullptr ? b.layout()->lineCount() : 1);
  }
  const int wanted = std::max(1, lines) * fm.lineSpacing() + 18;
  const int maxH = window() != nullptr ? std::max(60, window()->height() * 2 / 5) : 300;
  edit_->setFixedHeight(std::clamp(wanted, fm.lineSpacing() * 2 + 18, maxH));
}

}  // namespace od::ui
