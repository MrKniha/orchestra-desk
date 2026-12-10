#include "od/ui/agents/AgentDialogs.hpp"

#include <QCloseEvent>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QFormLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTabWidget>
#include <QVBoxLayout>

namespace od::ui {

namespace {

QString q(const std::string& s) {
  return QString::fromStdString(s);
}

QString joined(const std::vector<std::string>& v) {
  QStringList out;
  for (const auto& s : v) out << q(s);
  return out.isEmpty() ? QObject::tr("none") : out.join(QStringLiteral(", "));
}

QLabel* value(const QString& text, QWidget* parent) {
  auto* l = new QLabel(text, parent);
  l->setWordWrap(true);
  l->setTextInteractionFlags(Qt::TextSelectableByMouse);
  return l;
}

}  // namespace

HandoffPreviewDialog::HandoffPreviewDialog(const core::agents::HandoffPrompt& prompt, const QString& rendered,
                                           QWidget* parent)
    : QDialog(parent), prompt_(prompt) {
  setObjectName(QStringLiteral("HandoffPreviewDialog"));
  setWindowTitle(tr("Approve a new agent"));
  setAttribute(Qt::WA_DeleteOnClose);
  auto* layout = new QVBoxLayout(this);
  auto* intro =
      new QLabel(tr("<b>%1</b> wants to start an agent with the role <b>%2</b>. Check what it may do before it starts.")
                     .arg(q(prompt.fromAgent).toHtmlEscaped(), q(prompt.role).toHtmlEscaped()),
                 this);
  intro->setWordWrap(true);
  layout->addWidget(intro);

  auto* form = new QFormLayout;
  form->addRow(tr("Goal:"), value(q(prompt.goal), this));
  QStringList risks;
  const auto permsJson = prompt.permissions.toJson();  // not a temporary: the loop reads a member of it
  for (const auto& r : permsJson["risks"]) risks << q(r.get<std::string>());
  auto* perms =
      value(risks.join(QStringLiteral(", ")) +
                (prompt.permissions.roots.empty() ? QString() : tr(" in %1").arg(joined(prompt.permissions.roots))),
            this);
  perms->setObjectName(QStringLiteral("HandoffPermissions"));
  form->addRow(tr("Permissions:"), perms);
  form->addRow(tr("Tools:"), value(joined(prompt.tools), this));
  form->addRow(tr("Skills:"), value(joined(prompt.skills), this));
  form->addRow(tr("MCP servers:"), value(joined(prompt.mcpServers), this));
  form->addRow(tr("Budget:"), value(tr("%1 tokens, %2 tool calls, %3 min")
                                        .arg(prompt.budget.maxTokens)
                                        .arg(prompt.budget.maxToolCalls)
                                        .arg(prompt.budget.maxWallMs / 60000),
                                    this));
  form->addRow(tr("SHA-256:"), value(q(core::agents::sha256Hex(rendered.toStdString())), this));
  layout->addLayout(form);

  auto* tabs = new QTabWidget(this);
  auto* text = new QPlainTextEdit(rendered, tabs);
  text->setReadOnly(true);
  text->setObjectName(QStringLiteral("HandoffRendered"));
  const QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
  text->setFont(mono);
  tabs->addTab(text, tr("Prompt"));
  editor_ = new QPlainTextEdit(q(prompt.toJson().dump(2)), tabs);
  editor_->setFont(mono);
  editor_->setObjectName(QStringLiteral("HandoffEditor"));
  editor_->setAccessibleName(tr("Edit the handoff as JSON"));
  tabs->addTab(editor_, tr("Edit"));
  layout->addWidget(tabs, 1);
  error_ = new QLabel(this);
  error_->setWordWrap(true);
  error_->setVisible(false);
  layout->addWidget(error_);

  auto* buttons = new QDialogButtonBox(this);
  auto* approveBtn = buttons->addButton(tr("Approve"), QDialogButtonBox::AcceptRole);
  auto* editBtn = buttons->addButton(tr("Approve with edits"), QDialogButtonBox::ActionRole);
  auto* rejectBtn = buttons->addButton(tr("Reject"), QDialogButtonBox::RejectRole);
  rejectBtn->setDefault(true);  // the safe choice is the default
  connect(approveBtn, &QPushButton::clicked, this, &HandoffPreviewDialog::approve);
  connect(editBtn, &QPushButton::clicked, this, &HandoffPreviewDialog::approveEdited);
  connect(rejectBtn, &QPushButton::clicked, this, &HandoffPreviewDialog::rejectHandoff);
  layout->addWidget(buttons);
  resize(720, 640);
}

void HandoffPreviewDialog::finish() {
  done_ = true;
  close();
}

void HandoffPreviewDialog::approve() {
  if (done_) return;
  emit approved();
  finish();
}

void HandoffPreviewDialog::approveEdited() {
  if (done_) return;
  try {
    auto edited = core::agents::HandoffPrompt::fromJson(nlohmann::json::parse(editor_->toPlainText().toStdString()));
    if (const auto missing = edited.problems(); !missing.empty()) {
      throw std::invalid_argument("missing " + missing.front());
    }
    emit approvedWithEdits(edited);
    finish();
  } catch (const std::exception& ex) {
    error_->setText(tr("The edited handoff is not valid: %1").arg(q(ex.what())));
    error_->setVisible(true);
  }
}

void HandoffPreviewDialog::rejectHandoff() {
  if (done_) return;
  emit rejected();
  finish();
}

void HandoffPreviewDialog::closeEvent(QCloseEvent* event) {
  if (!done_) {
    done_ = true;
    emit rejected();  // closing the window is a "no"
  }
  event->accept();
}

UserQuestionDialog::UserQuestionDialog(const QString& question, const QStringList& options, QWidget* parent)
    : QDialog(parent) {
  setObjectName(QStringLiteral("UserQuestionDialog"));
  setWindowTitle(tr("The orchestrator asks"));
  setAttribute(Qt::WA_DeleteOnClose);
  auto* layout = new QVBoxLayout(this);
  auto* label = new QLabel(question, this);
  label->setWordWrap(true);
  label->setTextInteractionFlags(Qt::TextSelectableByMouse);
  layout->addWidget(label);
  answer_ = new QComboBox(this);
  answer_->setEditable(true);
  answer_->addItems(options);
  answer_->setAccessibleName(tr("Your answer"));
  layout->addWidget(answer_);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
  connect(buttons, &QDialogButtonBox::accepted, this, [this] { answerWith(answer_->currentText()); });
  connect(buttons, &QDialogButtonBox::rejected, this, [this] { answerWith({}); });
  connect(this, &QDialog::rejected, this, [this] { answerWith({}); });
  layout->addWidget(buttons);
}

void UserQuestionDialog::answerWith(const QString& text) {
  if (done_) return;
  done_ = true;
  emit answered(text);
  close();
}

}  // namespace od::ui
