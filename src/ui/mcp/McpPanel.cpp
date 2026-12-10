#include "od/ui/mcp/McpPanel.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSplitter>
#include <QTableWidget>
#include <QVBoxLayout>

namespace od::ui {

// ---------------------------------------------------------------- dialog

McpServerDialog::McpServerDialog(QWidget* parent) : QDialog(parent) {
  setWindowTitle(tr("Add MCP server"));
  auto* form = new QFormLayout;
  name_ = new QLineEdit(this);
  name_->setPlaceholderText(QStringLiteral("files"));
  name_->setValidator(nullptr);
  transport_ = new QComboBox(this);
  transport_->addItem(tr("Local program (stdio)"), QStringLiteral("stdio"));
  transport_->addItem(tr("Remote (Streamable HTTP)"), QStringLiteral("http"));
  transport_->addItem(tr("Remote (legacy HTTP+SSE)"), QStringLiteral("sse"));
  target_ = new QLineEdit(this);
  trusted_ = new QCheckBox(tr("Trust this server (its tool hints may lower the risk; calls still follow your rules)"), this);
  warning_ = new QLabel(this);
  warning_->setWordWrap(true);
  warning_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  warning_->setObjectName(QStringLiteral("McpWarning"));
  form->addRow(tr("Name"), name_);
  form->addRow(tr("Type"), transport_);
  form->addRow(tr("Command or URL"), target_);
  form->addRow(trusted_);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
  add_ = buttons->addButton(tr("Add server"), QDialogButtonBox::AcceptRole);
  // Adding runs a program: never the default button, Enter does not confirm.
  add_->setAutoDefault(false);
  buttons->button(QDialogButtonBox::Cancel)->setDefault(true);
  connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  auto* layout = new QVBoxLayout(this);
  layout->addLayout(form);
  layout->addWidget(warning_);
  layout->addWidget(buttons);
  connect(name_, &QLineEdit::textChanged, this, &McpServerDialog::update);
  connect(target_, &QLineEdit::textChanged, this, &McpServerDialog::update);
  connect(transport_, &QComboBox::currentIndexChanged, this, &McpServerDialog::update);
  update();
}

QStringList McpServerDialog::splitCommand(const QString& line) {
  QStringList out;
  QString cur;
  bool quoted = false;
  bool any = false;
  for (const QChar c : line) {
    if (c == QLatin1Char('"')) {
      quoted = !quoted;
      any = true;
    } else if (c.isSpace() && !quoted) {
      if (any) {
        out << cur;
      }
      cur.clear();
      any = false;
    } else {
      cur += c;
      any = true;
    }
  }
  if (any) {
    out << cur;
  }
  return out;
}

McpServerDraft McpServerDialog::draft() const {
  McpServerDraft d;
  d.name = name_->text().trimmed();
  d.transport = transport_->currentData().toString();
  d.trusted = trusted_->isChecked();
  if (d.transport == QLatin1String("stdio")) {
    auto parts = splitCommand(target_->text());
    if (!parts.isEmpty()) {
      d.command = parts.takeFirst();
      d.args = parts;
    }
  } else {
    d.url = target_->text().trimmed();
  }
  return d;
}

void McpServerDialog::setDraft(const McpServerDraft& d) {
  name_->setText(d.name);
  transport_->setCurrentIndex(std::max(0, transport_->findData(d.transport)));
  if (d.transport == QLatin1String("stdio")) {
    QStringList parts{d.command};
    for (const auto& a : d.args) {
      parts << (a.contains(QLatin1Char(' ')) ? QLatin1Char('"') + a + QLatin1Char('"') : a);
    }
    target_->setText(parts.join(QLatin1Char(' ')));
  } else {
    target_->setText(d.url);
  }
  trusted_->setChecked(d.trusted);
}

void McpServerDialog::update() {
  const auto d = draft();
  static const QRegularExpression kName(QStringLiteral("^[A-Za-z0-9_-]{1,32}$"));
  const bool stdio = d.transport == QLatin1String("stdio");
  target_->setPlaceholderText(stdio ? QStringLiteral("npx -y @modelcontextprotocol/server-filesystem .")
                                    : QStringLiteral("https://example.com/mcp"));
  bool ok = kName.match(d.name).hasMatch();
  if (stdio) {
    ok = ok && !d.command.isEmpty();
    QStringList shown{d.command};
    shown << d.args;
    warning_->setText(d.command.isEmpty()
                          ? tr("Enter the command that starts the server.")
                          : tr("⚠ This runs the following program on your computer, inside the sandbox:\n%1\n"
                               "Only add servers you trust. Its tools still ask before they act.")
                                .arg(shown.join(QLatin1Char(' '))));
  } else {
    const QUrl url(d.url);
    ok = ok && url.isValid() && (url.scheme() == QLatin1String("https") || url.scheme() == QLatin1String("http"));
    warning_->setText(d.url.isEmpty() ? tr("Enter the server URL.")
                                      : tr("⚠ This app will send tool calls and their arguments to:\n%1").arg(d.url));
  }
  add_->setEnabled(ok);
}

// ---------------------------------------------------------------- panel

namespace {

QTableWidgetItem* item(const QString& text) {
  auto* i = new QTableWidgetItem(text);
  i->setFlags(i->flags() & ~Qt::ItemIsEditable);
  return i;
}

QString stateLabel(const QString& state) {
  if (state == QLatin1String("connected")) {
    return QStringLiteral("● ") + McpPanel::tr("connected");
  }
  if (state == QLatin1String("connecting")) {
    return QStringLiteral("◌ ") + McpPanel::tr("connecting");
  }
  if (state == QLatin1String("error")) {
    return QStringLiteral("✕ ") + McpPanel::tr("error");
  }
  return QStringLiteral("○ ") + McpPanel::tr("disconnected");
}

}  // namespace

McpPanel::McpPanel(QWidget* parent) : QWidget(parent) {
  auto* split = new QSplitter(Qt::Vertical, this);

  auto* top = new QWidget(split);
  auto* topLayout = new QVBoxLayout(top);
  topLayout->setContentsMargins(0, 0, 0, 0);
  servers_ = new QTableWidget(0, 5, top);
  servers_->setObjectName(QStringLiteral("McpServers"));
  servers_->setAccessibleName(tr("MCP servers"));
  servers_->setHorizontalHeaderLabels({tr("Server"), tr("State"), tr("Trust"), tr("Tools / resources / prompts"),
                                       tr("Command or URL")});
  servers_->horizontalHeader()->setStretchLastSection(true);
  servers_->verticalHeader()->hide();
  servers_->setSelectionBehavior(QAbstractItemView::SelectRows);
  servers_->setSelectionMode(QAbstractItemView::SingleSelection);
  changed_ = new QLabel(top);
  changed_->setObjectName(QStringLiteral("McpChanged"));
  changed_->setWordWrap(true);
  changed_->hide();
  approve_ = new QPushButton(tr("Review and approve changes"), top);
  approve_->hide();
  auto* buttons = new QHBoxLayout;
  auto* add = new QPushButton(tr("Add…"), top);
  auto* import = new QPushButton(tr("Import Claude Desktop config…"), top);
  reconnect_ = new QPushButton(tr("Reconnect"), top);
  disconnect_ = new QPushButton(tr("Disconnect"), top);
  remove_ = new QPushButton(tr("Remove"), top);
  for (auto* b : {add, import, reconnect_, disconnect_, remove_}) {
    buttons->addWidget(b);
  }
  buttons->addStretch(1);
  topLayout->addWidget(servers_, 1);
  topLayout->addWidget(changed_);
  topLayout->addWidget(approve_);
  topLayout->addLayout(buttons);

  auto* bottom = new QWidget(split);
  auto* bottomLayout = new QVBoxLayout(bottom);
  bottomLayout->setContentsMargins(0, 0, 0, 0);
  auto* bar = new QHBoxLayout;
  logServer_ = new QComboBox(bottom);
  logServer_->setAccessibleName(tr("Server whose log is shown"));
  filter_ = new QLineEdit(bottom);
  filter_->setPlaceholderText(tr("Filter by method"));
  filter_->setClearButtonEnabled(true);
  auto* copy = new QPushButton(tr("Copy as JSON"), bottom);
  bar->addWidget(logServer_);
  bar->addWidget(filter_, 1);
  bar->addWidget(copy);
  log_ = new QTableWidget(0, 5, bottom);
  log_->setObjectName(QStringLiteral("McpLog"));
  log_->setAccessibleName(tr("MCP log"));
  log_->setHorizontalHeaderLabels({tr("Time"), tr("Direction"), tr("Method"), tr("Latency"), tr("Message")});
  log_->horizontalHeader()->setStretchLastSection(true);
  log_->verticalHeader()->hide();
  log_->setSelectionBehavior(QAbstractItemView::SelectRows);
  bottomLayout->addLayout(bar);
  bottomLayout->addWidget(log_, 1);

  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->addWidget(split);

  connect(add, &QPushButton::clicked, this, [this] {
    McpServerDialog dialog(this);
    if (dialog.exec() == QDialog::Accepted) {
      emit addRequested(dialog.draft());
    }
  });
  connect(import, &QPushButton::clicked, this, [this] {
    const auto file = QFileDialog::getOpenFileName(this, tr("Import Claude Desktop config"), {},
                                                   tr("JSON files (*.json)"));
    if (!file.isEmpty()) {
      emit importRequested(file);
    }
  });
  connect(reconnect_, &QPushButton::clicked, this, [this] { emit reconnectRequested(selectedServer()); });
  connect(disconnect_, &QPushButton::clicked, this, [this] { emit disconnectRequested(selectedServer()); });
  connect(remove_, &QPushButton::clicked, this, [this] { emit removeRequested(selectedServer()); });
  connect(approve_, &QPushButton::clicked, this, [this] { emit approveRequested(selectedServer()); });
  connect(servers_, &QTableWidget::itemSelectionChanged, this, &McpPanel::selectionChanged);
  connect(filter_, &QLineEdit::textChanged, this, &McpPanel::applyFilter);
  connect(logServer_, &QComboBox::currentTextChanged, this, &McpPanel::logServerChanged);
  connect(copy, &QPushButton::clicked, this, [this] { QApplication::clipboard()->setText(selectedLogJson()); });
  selectionChanged();
}

void McpPanel::setServers(const QList<McpServerRow>& servers) {
  const auto selected = selectedServer();
  rows_ = servers;
  servers_->setRowCount(static_cast<int>(servers.size()));
  int row = 0;
  for (const auto& s : servers) {
    servers_->setItem(row, 0, item(s.name));
    auto* state = item(stateLabel(s.state));
    state->setToolTip(s.error);
    servers_->setItem(row, 1, state);
    servers_->setItem(row, 2, item(s.trusted ? tr("trusted") : tr("untrusted (asks every call)")));
    servers_->setItem(row, 3, item(QStringLiteral("%1 / %2 / %3").arg(s.tools).arg(s.resources).arg(s.prompts)));
    auto* cmd = item(s.command);
    cmd->setToolTip(s.command);
    servers_->setItem(row, 4, cmd);
    if (s.name == selected) {
      servers_->selectRow(row);
    }
    ++row;
  }
  const auto current = logServer_->currentText();
  logServer_->blockSignals(true);
  logServer_->clear();
  for (const auto& s : servers) {
    logServer_->addItem(s.name);
  }
  const int idx = logServer_->findText(current);
  logServer_->setCurrentIndex(idx >= 0 ? idx : 0);
  logServer_->blockSignals(false);
  if (logServer_->currentText() != current) {
    emit logServerChanged(logServer_->currentText());
  }
  selectionChanged();
}

void McpPanel::setLog(const QString& server, const QList<McpLogRow>& rows) {
  if (server != logServer_->currentText()) {
    return;
  }
  log_->setRowCount(static_cast<int>(rows.size()));
  int r = 0;
  for (const auto& e : rows) {
    log_->setItem(r, 0, item(QDateTime::fromMSecsSinceEpoch(e.timeMs).toString(QStringLiteral("HH:mm:ss.zzz"))));
    const QString dir = e.kind == QLatin1String("stderr") ? QStringLiteral("stderr")
                        : e.outgoing                       ? QStringLiteral("→ ") + e.kind
                                                           : QStringLiteral("← ") + e.kind;
    log_->setItem(r, 1, item(dir));
    log_->setItem(r, 2, item(e.method));
    log_->setItem(r, 3, item(e.latencyMs ? QStringLiteral("%1 ms").arg(*e.latencyMs) : QString()));
    auto* text = item(e.text.left(500));
    text->setData(Qt::UserRole, e.text);
    log_->setItem(r, 4, text);
    ++r;
  }
  applyFilter();
  log_->scrollToBottom();
}

QString McpPanel::selectedServer() const {
  const auto rows = servers_->selectionModel()->selectedRows();
  if (rows.isEmpty()) {
    return {};
  }
  return servers_->item(rows.front().row(), 0)->text();
}

QString McpPanel::logServer() const { return logServer_->currentText(); }

QString McpPanel::selectedLogJson() const {
  const auto rows = log_->selectionModel()->selectedRows();
  QStringList out;
  for (const auto& r : rows) {
    const auto text = log_->item(r.row(), 4)->data(Qt::UserRole).toString();
    const auto doc = QJsonDocument::fromJson(text.toUtf8());
    out << (doc.isNull() ? text : QString::fromUtf8(doc.toJson(QJsonDocument::Indented)).trimmed());
  }
  return out.join(QLatin1Char('\n'));
}

void McpPanel::applyFilter() {
  const auto f = filter_->text().trimmed();
  for (int r = 0; r < log_->rowCount(); ++r) {
    const auto* m = log_->item(r, 2);
    log_->setRowHidden(r, !f.isEmpty() && (m == nullptr || !m->text().contains(f, Qt::CaseInsensitive)));
  }
}

void McpPanel::selectionChanged() {
  const auto name = selectedServer();
  const McpServerRow* row = nullptr;
  for (const auto& s : rows_) {
    if (s.name == name) {
      row = &s;
    }
  }
  reconnect_->setEnabled(row != nullptr);
  disconnect_->setEnabled(row != nullptr && row->state != QLatin1String("disconnected"));
  remove_->setEnabled(row != nullptr);
  const bool changed = row != nullptr && !row->changedTools.isEmpty();
  changed_->setVisible(changed);
  approve_->setVisible(changed);
  if (changed) {
    changed_->setText(tr("⚠ %1 changed the description of: %2. A changed description can hide new instructions; "
                         "these tools ask before every call until you approve the change.")
                          .arg(row->name, row->changedTools.join(QStringLiteral(", "))));
  }
}

}  // namespace od::ui
