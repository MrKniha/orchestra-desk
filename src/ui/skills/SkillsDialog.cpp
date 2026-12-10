#include "od/ui/skills/SkillsDialog.hpp"

#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTabWidget>
#include <QTableWidget>
#include <QTextBrowser>
#include <QVBoxLayout>

#include "od/ui/markdown/MarkdownRenderer.hpp"

namespace od::ui {
namespace {

QTableWidgetItem* cell(const QString& text) {
  auto* i = new QTableWidgetItem(text);
  i->setFlags(i->flags() & ~Qt::ItemIsEditable);
  i->setToolTip(text);
  return i;
}

QLabel* wrapped(const QString& text, QWidget* parent) {
  auto* l = new QLabel(text, parent);
  l->setWordWrap(true);
  l->setTextInteractionFlags(Qt::TextSelectableByMouse);
  return l;
}

}  // namespace

SkillPreviewDialog::SkillPreviewDialog(const SkillPreview& p, QWidget* parent) : QDialog(parent) {
  setWindowTitle(tr("Install skill %1").arg(p.name.isEmpty() ? tr("(invalid)") : p.name));
  resize(760, 620);
  auto* layout = new QVBoxLayout(this);

  warning_ =
      wrapped(p.foreign ? tr("⚠ Third-party skill from %1. Its instructions and scripts were written by someone else. "
                             "They can try to steer the assistant; they never get more permissions than you grant, and "
                             "every script asks before its first run. Install only if you trust the source.")
                              .arg(p.origin)
                        : tr("Skill from your own folder: %1").arg(p.origin),
              this);
  warning_->setObjectName(p.foreign ? QStringLiteral("SkillForeignWarning") : QStringLiteral("SkillLocalNote"));
  if (p.foreign) {
    warning_->setStyleSheet(
        QStringLiteral("QLabel { border: 2px solid #d97706; border-radius: 6px; padding: 8px; "
                       "font-weight: 600; }"));
  }
  layout->addWidget(warning_);

  auto* form = new QFormLayout;
  form->addRow(tr("Name"), wrapped(p.name, this));
  form->addRow(tr("Version"), wrapped(p.version, this));
  form->addRow(tr("Description"), wrapped(p.description, this));
  if (!p.author.isEmpty()) {
    form->addRow(tr("Author"), wrapped(p.author, this));
  }
  if (!p.license.isEmpty()) {
    form->addRow(tr("License"), wrapped(p.license, this));
  }
  form->addRow(tr("Permissions"),
               wrapped(p.permissions.isEmpty() ? tr("none declared") : p.permissions.join(QStringLiteral(", ")), this));
  form->addRow(tr("Runtimes"),
               wrapped(p.runtimes.isEmpty() ? tr("none") : p.runtimes.join(QStringLiteral(", ")), this));
  if (!p.requires_.isEmpty()) {
    form->addRow(tr("Requires"), wrapped(p.requires_.join(QStringLiteral(", ")), this));
  }
  form->addRow(tr("Origin"), wrapped(p.origin, this));
  layout->addLayout(form);

  QStringList issues;
  for (const auto& e : p.errors) {
    issues << QStringLiteral("✕ ") + e;
  }
  for (const auto& c : p.conflicts) {
    issues << QStringLiteral("✕ ") + c;
  }
  for (const auto& w : p.warnings) {
    issues << QStringLiteral("⚠ ") + w;
  }
  problems_ = wrapped(issues.join(QLatin1Char('\n')), this);
  problems_->setObjectName(QStringLiteral("SkillProblems"));
  problems_->setVisible(!issues.isEmpty());
  layout->addWidget(problems_);

  auto* tabs = new QTabWidget(this);
  auto* rendered = new QTextBrowser(tabs);
  rendered->setOpenLinks(false);
  const auto doc =
      markdown::renderMarkdown(p.skillMd, tokensFor(palette().color(QPalette::Window).lightness() < 128), font());
  rendered->setDocument(doc.document->clone(rendered));
  raw_ = new QPlainTextEdit(p.skillMd, tabs);
  raw_->setReadOnly(true);
  files_ = new QTableWidget(static_cast<int>(p.files.size()), 2, tabs);
  files_->setHorizontalHeaderLabels({tr("File"), tr("SHA-256")});
  files_->horizontalHeader()->setStretchLastSection(true);
  files_->verticalHeader()->hide();
  int r = 0;
  for (const auto& [path, hash] : p.files) {
    files_->setItem(r, 0, cell(path));
    files_->setItem(r, 1, cell(hash));
    ++r;
  }
  tabs->addTab(rendered, tr("SKILL.md"));
  tabs->addTab(raw_, tr("Raw"));
  tabs->addTab(files_, tr("Files (%1)").arg(p.files.size()));
  layout->addWidget(tabs, 1);

  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
  install_ = buttons->addButton(tr("Install and enable"), QDialogButtonBox::AcceptRole);
  install_->setAutoDefault(false);
  buttons->button(QDialogButtonBox::Cancel)->setDefault(true);
  install_->setEnabled(p.errors.isEmpty() && p.conflicts.isEmpty() && !p.name.isEmpty());
  connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  layout->addWidget(buttons);
}

SkillsDialog::SkillsDialog(QWidget* parent) : QDialog(parent) {
  setWindowTitle(tr("Skills"));
  resize(820, 480);
  auto* layout = new QVBoxLayout(this);
  table_ = new QTableWidget(0, 5, this);
  table_->setObjectName(QStringLiteral("SkillsTable"));
  table_->setAccessibleName(tr("Installed skills"));
  table_->setHorizontalHeaderLabels({tr("Skill"), tr("Version"), tr("State"), tr("Source"), tr("Description")});
  table_->horizontalHeader()->setStretchLastSection(true);
  table_->verticalHeader()->hide();
  table_->setSelectionBehavior(QAbstractItemView::SelectRows);
  table_->setSelectionMode(QAbstractItemView::SingleSelection);
  layout->addWidget(table_, 1);
  status_ = new QLabel(this);
  status_->setWordWrap(true);
  layout->addWidget(status_);

  auto* row = new QHBoxLayout;
  auto* folder = new QPushButton(tr("Import folder…"), this);
  auto* zip = new QPushButton(tr("Import ZIP…"), this);
  auto* git = new QPushButton(tr("Import from git…"), this);
  toggle_ = new QPushButton(tr("Disable"), this);
  version_ = new QComboBox(this);
  version_->setAccessibleName(tr("Active version"));
  remove_ = new QPushButton(tr("Remove"), this);
  approve_ = new QPushButton(tr("Approve changes"), this);
  for (QWidget* w : std::initializer_list<QWidget*>{folder, zip, git, toggle_, version_, approve_, remove_}) {
    row->addWidget(w);
  }
  row->addStretch(1);
  layout->addLayout(row);
  auto* close = new QDialogButtonBox(QDialogButtonBox::Close, this);
  connect(close, &QDialogButtonBox::rejected, this, &QDialog::reject);
  layout->addWidget(close);

  connect(folder, &QPushButton::clicked, this, [this] {
    const auto dir = QFileDialog::getExistingDirectory(this, tr("Skill folder"));
    if (!dir.isEmpty()) {
      emit importFolderRequested(dir);
    }
  });
  connect(zip, &QPushButton::clicked, this, [this] {
    const auto file = QFileDialog::getOpenFileName(this, tr("Skill ZIP"), {}, tr("ZIP archives (*.zip)"));
    if (!file.isEmpty()) {
      emit importZipRequested(file);
    }
  });
  connect(git, &QPushButton::clicked, this, [this] {
    bool ok = false;
    const auto url =
        QInputDialog::getText(this, tr("Import from git"), tr("Repository URL"), QLineEdit::Normal, {}, &ok);
    if (!ok || url.trimmed().isEmpty()) {
      return;
    }
    const auto ref = QInputDialog::getText(
        this, tr("Import from git"), tr("Tag, branch or commit (empty = default branch)"), QLineEdit::Normal, {}, &ok);
    if (ok) {
      emit importGitRequested(url.trimmed(), ref.trimmed());
    }
  });
  connect(toggle_, &QPushButton::clicked, this, [this] {
    for (const auto& r : rows_) {
      if (r.name == selected()) {
        emit enabledChanged(r.name, !r.enabled);
      }
    }
  });
  connect(version_, &QComboBox::activated, this,
          [this](int i) { emit versionChosen(selected(), version_->itemText(i)); });
  connect(remove_, &QPushButton::clicked, this, [this] { emit removeRequested(selected()); });
  connect(approve_, &QPushButton::clicked, this, [this] { emit approveRequested(selected()); });
  connect(table_, &QTableWidget::itemSelectionChanged, this, &SkillsDialog::selectionChanged);
  selectionChanged();
}

void SkillsDialog::setSkills(const QList<SkillRow>& rows) {
  const auto keep = selected();
  rows_ = rows;
  table_->setRowCount(static_cast<int>(rows.size()));
  int r = 0;
  for (const auto& s : rows) {
    table_->setItem(r, 0, cell(s.name));
    table_->setItem(r, 1, cell(s.activeVersion));
    QString state = s.enabled ? tr("enabled") : tr("disabled");
    if (s.changed) {
      state = tr("changed outside the app: approve again");
    } else if (!s.problem.isEmpty()) {
      state = s.problem;
    }
    table_->setItem(r, 2, cell(state));
    table_->setItem(r, 3, cell((s.foreign ? tr("third-party: ") : QString()) + s.origin));
    table_->setItem(r, 4, cell(s.description));
    if (s.name == keep) {
      table_->selectRow(r);
    }
    ++r;
  }
  selectionChanged();
}

void SkillsDialog::setBusy(const QString& message) {
  status_->setText(message);
}

QString SkillsDialog::selected() const {
  const auto sel = table_->selectionModel()->selectedRows();
  return sel.isEmpty() ? QString() : table_->item(sel.front().row(), 0)->text();
}

void SkillsDialog::selectionChanged() {
  const SkillRow* row = nullptr;
  for (const auto& r : rows_) {
    if (r.name == selected()) {
      row = &r;
    }
  }
  toggle_->setEnabled(row != nullptr);
  toggle_->setText(row != nullptr && !row->enabled ? tr("Enable") : tr("Disable"));
  remove_->setEnabled(row != nullptr);
  approve_->setVisible(row != nullptr && row->changed);
  version_->clear();
  version_->setEnabled(row != nullptr && row->versions.size() > 1);
  if (row != nullptr) {
    version_->addItems(row->versions);
    version_->setCurrentText(row->activeVersion);
  }
}

}  // namespace od::ui
