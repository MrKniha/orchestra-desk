#include "od/ui/permissions/PermissionDialog.hpp"

#include <algorithm>

#include <QFontDatabase>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

#include "od/ui/mascot/Mascot.hpp"

namespace od::ui {

using core::tools::PromptAnswer;
using core::tools::RiskClass;

namespace {

QString qs(const std::string& s) {
  return QString::fromStdString(s);
}

// Colour by risk (spec 5.10.2); text says the class too, so colour is never the only signal.
QString riskStyle(RiskClass risk) {
  switch (risk) {
    case RiskClass::Read:
      return QStringLiteral("background:#2e7d32;");
    case RiskClass::Write:
    case RiskClass::Network:
      return QStringLiteral("background:#b25e00;");
    case RiskClass::Delete:
    case RiskClass::Execute:
    case RiskClass::ExternalSideEffect:
      return QStringLiteral("background:#c62828;");
  }
  return {};
}

QString previewText(const nlohmann::json& preview) {
  if (preview.contains("diff") && preview["diff"].is_string()) {
    return qs(preview["diff"].get<std::string>());
  }
  if (preview.value("kind", "") == "delete" && preview.contains("files")) {
    QString out = QObject::tr("%1 entries will be deleted:").arg(preview.value("entries", 0)) + QLatin1Char('\n');
    for (const auto& f : preview["files"]) {
      out += qs(f.is_string() ? f.get<std::string>() : f.dump()) + QLatin1Char('\n');
    }
    return out;
  }
  return qs(preview.dump(2));
}

QPlainTextEdit* monoBox(const QString& text, int maxHeight) {
  auto* box = new QPlainTextEdit(text);
  box->setReadOnly(true);
  box->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
  box->setLineWrapMode(QPlainTextEdit::NoWrap);
  box->setMaximumHeight(maxHeight);
  return box;
}

}  // namespace

PermissionDialog::PermissionDialog(const core::tools::PermissionPrompt& prompt, QWidget* parent) : QDialog(parent) {
  setObjectName(QStringLiteral("PermissionDialog"));
  setWindowTitle(tr("Permission needed"));
  setModal(true);
  setAttribute(Qt::WA_DeleteOnClose);
  const auto& p = prompt.prepared;
  const auto& call = prompt.call;

  auto* layout = new QVBoxLayout(this);
  auto* title = new QLabel(
      tr("<b>%1</b> wants to: %2")
          .arg(qs(call.requestedByAgent.empty() ? std::string("An agent") : call.requestedByAgent).toHtmlEscaped(),
               qs(p.summary).toHtmlEscaped()));
  title->setWordWrap(true);
  auto* head = new QHBoxLayout;
  auto* mascot = new MascotWidget(48, this);  // spec 15.3.4
  mascot->setObjectName(QStringLiteral("PermissionMascot"));
  mascot->animator().setState(MascotState::WaitingApproval);
  head->addWidget(mascot, 0, Qt::AlignTop);
  head->addWidget(title, 1);
  layout->addLayout(head);

  auto* form = new QFormLayout;
  auto* risk = new QLabel(qs(std::string(core::tools::toString(p.risk))).toUpper());
  risk->setObjectName(QStringLiteral("RiskBadge"));
  risk->setStyleSheet(riskStyle(p.risk) + QStringLiteral("color:white; padding:2px 8px; border-radius:6px;"));
  risk->setAccessibleName(tr("Risk class: %1").arg(qs(std::string(core::tools::toString(p.risk)))));
  form->addRow(tr("Risk:"), risk);
  form->addRow(tr("Tool:"), new QLabel(qs(call.qualifiedName())));
  form->addRow(tr("Project:"), new QLabel(qs(prompt.request.projectId)));
  if (p.path) {
    form->addRow(tr("Path:"), new QLabel(qs(*p.path)));
  }
  if (p.program) {
    form->addRow(tr("Program:"), new QLabel(qs(*p.program)));
  }
  if (p.domain) {
    form->addRow(tr("Domain:"), new QLabel(qs(*p.domain)));
  }
  if (p.risk == RiskClass::Execute) {
    form->addRow(tr("Sandbox:"),
                 new QLabel(p.sandboxed ? tr("yes") : tr("<b>NO</b>: the command runs with your full permissions")));
  }
  auto* why = new QLabel(qs(prompt.verdictReason));
  why->setWordWrap(true);
  form->addRow(tr("Why asked:"), why);
  layout->addLayout(form);

  if (prompt.request.tainted) {
    auto* warn =
        new QLabel(tr("⚠ This conversation contains untrusted content (tool, file or web output). It may "
                      "try to make the agent do something you did not ask for."));
    warn->setObjectName(QStringLiteral("TaintWarning"));
    warn->setWordWrap(true);
    layout->addWidget(warn);
  }
  if (p.preview.value("carriesData", false)) {
    auto* warn =
        new QLabel(tr("⚠ The URL carries data (query, fragment or a long path). Check that it does not "
                      "send anything from your conversation."));
    warn->setObjectName(QStringLiteral("DataUrlWarning"));
    warn->setWordWrap(true);
    layout->addWidget(warn);
  }

  layout->addWidget(new QLabel(tr("Preview:")));
  layout->addWidget(monoBox(previewText(p.preview), 260));
  layout->addWidget(new QLabel(tr("Arguments (from the agent, not verified):")));
  layout->addWidget(monoBox(qs(call.arguments.dump(2)), 120));

  queued_ = new QLabel;
  queued_->setVisible(false);
  layout->addWidget(queued_);

  auto* row = new QHBoxLayout;
  const auto add = [&](PromptAnswer a, const QString& text, const char* name) {
    auto* b = new QPushButton(text);
    b->setObjectName(QLatin1String(name));
    b->setAutoDefault(false);
    connect(b, &QPushButton::clicked, this, [this, a] { choose(a); });
    buttons_[a] = b;
    row->addWidget(b);
    return b;
  };
  add(PromptAnswer::AllowOnce, tr("Allow once"), "AllowOnce");
  add(PromptAnswer::AllowTask, tr("Allow for this task"), "AllowTask");
  add(PromptAnswer::AllowAgent, tr("Allow for this agent in the project"), "AllowAgent")
      ->setVisible(prompt.agentGrantAllowed);
  row->addStretch(1);
  auto* deny = add(PromptAnswer::Deny, tr("Deny"), "Deny");
  add(PromptAnswer::DenyAndStop, tr("Deny and stop agent"), "DenyAndStop");
  deny->setAutoDefault(true);
  deny->setDefault(true);
  layout->addLayout(row);
  deny->setFocus();
  // Escape and closing the window count as Deny.
  connect(this, &QDialog::rejected, this, [this] { choose(PromptAnswer::Deny); });
}

QPushButton* PermissionDialog::button(PromptAnswer answer) const {
  const auto it = buttons_.find(answer);
  return it == buttons_.end() ? nullptr : it->second;
}

void PermissionDialog::setQueued(int waiting) {
  queued_->setText(tr("%n more request(s) waiting", nullptr, waiting));
  queued_->setVisible(waiting > 0);
}

void PermissionDialog::choose(PromptAnswer answer) {
  if (done_) {
    return;
  }
  done_ = true;
  emit answered(answer);
  if (isVisible()) {
    done(answer == PromptAnswer::Deny || answer == PromptAnswer::DenyAndStop ? Rejected : Accepted);
  }
}

PermissionPrompter::PermissionPrompter(QWidget* window) : QObject(window), window_(window) {}

PermissionPrompter::~PermissionPrompter() {
  cancelAll();
}

int PermissionPrompter::pending() const {
  return static_cast<int>(queue_.size()) + (current_ ? 1 : 0);
}

void PermissionPrompter::ask(const core::tools::PermissionPrompt& prompt, std::function<void(PromptAnswer)> answer) {
  queue_.push_back({prompt, std::move(answer)});
  if (dialog_) {
    dialog_->setQueued(static_cast<int>(queue_.size()));
  }
  emit pendingChanged(pending());
  if (!current_) {
    showNext();
  }
}

QStringList PermissionPrompter::pendingSummaries() const {
  QStringList out;
  if (current_) {
    out << currentSummary_;
  }
  for (const auto& item : queue_) {
    out << QString::fromStdString(item.prompt.prepared.summary);
  }
  return out;
}

void PermissionPrompter::showNext() {
  if (queue_.empty()) {
    return;
  }
  Item item = std::move(queue_.front());
  queue_.pop_front();
  current_ = std::move(item.answer);
  currentSummary_ = QString::fromStdString(item.prompt.prepared.summary);
  currentId_ = item.prompt.id;
  auto* dlg = new PermissionDialog(item.prompt, window_);
  dialog_ = dlg;
  dlg->setQueued(static_cast<int>(queue_.size()));
  connect(dlg, &PermissionDialog::answered, this, [this](PromptAnswer a) { finishCurrent(a); });
  if (timeoutSec_ > 0) {
    QTimer::singleShot(timeoutSec_ * 1000, dlg, [dlg] { dlg->reject(); });
  }
  dlg->open();
}

void PermissionPrompter::finishCurrent(PromptAnswer answer) {
  auto done = std::move(current_);
  current_ = nullptr;
  dialog_ = nullptr;
  currentSummary_.clear();
  currentId_.clear();
  if (done) {
    done(answer);
  }
  emit pendingChanged(pending());
  // The next dialog opens after this one has closed.
  QTimer::singleShot(0, this, [this] {
    if (!current_) {
      showNext();
    }
  });
}

void PermissionPrompter::cancel(const std::string& promptId) {
  if (current_ && currentId_ == promptId) {
    if (dialog_) {
      dialog_->reject();  // answers Deny through finishCurrent
    } else {
      finishCurrent(PromptAnswer::Deny);
    }
    return;
  }
  const auto it = std::find_if(queue_.begin(), queue_.end(), [&](const Item& i) { return i.prompt.id == promptId; });
  if (it != queue_.end()) {
    auto answer = std::move(it->answer);
    queue_.erase(it);
    if (dialog_) {
      dialog_->setQueued(static_cast<int>(queue_.size()));
    }
    answer(PromptAnswer::Deny);
    emit pendingChanged(pending());
  }
}

void PermissionPrompter::cancelAll() {
  auto queue = std::move(queue_);
  queue_.clear();
  if (dialog_) {
    dialog_->reject();  // answers Deny through finishCurrent
  }
  for (auto& item : queue) {
    item.answer(PromptAnswer::Deny);
  }
  emit pendingChanged(pending());
}

}  // namespace od::ui
