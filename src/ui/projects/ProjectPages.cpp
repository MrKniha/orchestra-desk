#include "od/ui/projects/ProjectPages.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QSplitter>
#include <QVBoxLayout>

namespace od::ui {
namespace {

QLabel* cardLabel(const QString& objectName, QWidget* parent) {
  auto* l = new QLabel(parent);
  l->setObjectName(objectName);
  l->setWordWrap(true);
  l->setTextFormat(Qt::PlainText);
  l->setTextInteractionFlags(Qt::TextSelectableByMouse);
  l->setAlignment(Qt::AlignTop | Qt::AlignLeft);
  return l;
}

QGroupBox* cardBox(const QString& title, QWidget* content, QWidget* parent) {
  auto* box = new QGroupBox(title, parent);
  auto* l = new QVBoxLayout(box);
  l->addWidget(content);
  return box;
}

QString listOrNone(const QStringList& items, const QString& none, int max = 6) {
  if (items.isEmpty()) {
    return none;
  }
  QStringList shown = items.mid(0, max);
  QString text = QStringLiteral("• ") + shown.join(QStringLiteral("\n• "));
  if (items.size() > max) {
    text += QStringLiteral("\n") + QObject::tr("…and %n more", nullptr, static_cast<int>(items.size() - max));
  }
  return text;
}

QSpinBox* spin(int min, int max, QWidget* parent) {
  auto* s = new QSpinBox(parent);
  s->setRange(min, max);
  return s;
}

}  // namespace

// ---- NewProjectDialog ----

NewProjectDialog::NewProjectDialog(const QString& defaultRoot, QWidget* parent)
    : QDialog(parent),
      name_(new QLineEdit(this)),
      description_(new QLineEdit(this)),
      folder_(new QLineEdit(this)),
      template_(new QComboBox(this)) {
  setObjectName(QStringLiteral("NewProjectDialog"));
  setWindowTitle(tr("New project"));
  auto* layout = new QVBoxLayout(this);
  auto* form = new QFormLayout;
  name_->setAccessibleName(tr("Project name"));
  name_->setMaxLength(200);
  form->addRow(tr("&Name:"), name_);
  description_->setAccessibleName(tr("Description"));
  form->addRow(tr("&Description:"), description_);
  auto* folderRow = new QHBoxLayout;
  folder_->setAccessibleName(tr("Project folder"));
  folder_->setPlaceholderText(tr("Default: %1").arg(defaultRoot + QStringLiteral("/…")));
  folderRow->addWidget(folder_, 1);
  auto* browse = new QPushButton(tr("Browse…"), this);
  connect(browse, &QPushButton::clicked, this, [this] {
    auto* dlg = new QFileDialog(this, tr("Project folder"));
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setFileMode(QFileDialog::Directory);
    dlg->setOption(QFileDialog::ShowDirsOnly);
    connect(dlg, &QFileDialog::fileSelected, folder_, &QLineEdit::setText);
    dlg->open();
  });
  folderRow->addWidget(browse);
  form->addRow(tr("&Folder:"), folderRow);
  template_->setAccessibleName(tr("Permission template"));
  template_->addItem(tr("Standard: reads in the workspace allowed, everything else asks"), QStringLiteral("standard"));
  template_->addItem(tr("Read-only: writing, deleting and commands are denied"), QStringLiteral("read-only"));
  template_->addItem(tr("Ask for everything, reads included"), QStringLiteral("ask-all"));
  form->addRow(tr("&Permissions:"), template_);
  layout->addLayout(form);
  auto* hint = new QLabel(tr("The folder gets project.db, artifacts/, workspace/ (where agents work), skills/, "
                             "backups/ and exports/. Pick an empty or new folder."),
                          this);
  hint->setWordWrap(true);
  hint->setEnabled(false);
  layout->addWidget(hint);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
  create_ = buttons->addButton(tr("Create"), QDialogButtonBox::AcceptRole);
  create_->setEnabled(false);
  connect(name_, &QLineEdit::textChanged, this,
          [this](const QString& t) { create_->setEnabled(!t.trimmed().isEmpty()); });
  connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  layout->addWidget(buttons);
  name_->setFocus();
}

QString NewProjectDialog::name() const {
  return name_->text().trimmed();
}
QString NewProjectDialog::description() const {
  return description_->text().trimmed();
}
QString NewProjectDialog::folder() const {
  return folder_->text().trimmed();
}
QString NewProjectDialog::permissionTemplate() const {
  return template_->currentData().toString();
}

// ---- ProjectOverviewPage ----

ProjectOverviewPage::ProjectOverviewPage(QWidget* parent)
    : QWidget(parent),
      title_(new QLabel(this)),
      agents_(cardLabel(QStringLiteral("AgentsCard"), this)),
      tasks_(cardLabel(QStringLiteral("TasksCard"), this)),
      pending_(cardLabel(QStringLiteral("PendingCard"), this)),
      errors_(cardLabel(QStringLiteral("ErrorsCard"), this)),
      artifacts_(cardLabel(QStringLiteral("ArtifactsCard"), this)),
      usage_(cardLabel(QStringLiteral("UsageCard"), this)),
      connections_(cardLabel(QStringLiteral("ConnectionsCard"), this)),
      approve_(new QPushButton(tr("Approve once"), this)),
      deny_(new QPushButton(tr("Deny"), this)),
      kill_(new QPushButton(tr("Stop all agents"), this)),
      resume_(new QPushButton(tr("Resume the scheduler"), this)) {
  setObjectName(QStringLiteral("ProjectOverview"));
  auto* outer = new QVBoxLayout(this);
  auto* scroll = new QScrollArea(this);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  auto* inner = new QWidget(scroll);
  auto* layout = new QVBoxLayout(inner);
  QFont tf = title_->font();
  tf.setPointSizeF(tf.pointSizeF() * 1.4);
  tf.setBold(true);
  title_->setFont(tf);
  title_->setWordWrap(true);
  layout->addWidget(title_);
  auto* controls = new QHBoxLayout;
  kill_->setObjectName(QStringLiteral("KillProjectButton"));
  kill_->setAccessibleName(tr("Kill switch: stop every agent of this project"));
  kill_->setToolTip(
      tr("Cancels model requests, tools and processes of this project's agents (Ctrl+Shift+K stops "
         "everything in the app)"));
  resume_->setObjectName(QStringLiteral("ResumeSchedulerButton"));
  resume_->setVisible(false);
  connect(kill_, &QPushButton::clicked, this, &ProjectOverviewPage::killRequested);
  connect(resume_, &QPushButton::clicked, this, &ProjectOverviewPage::resumeRequested);
  controls->addWidget(kill_);
  controls->addWidget(resume_);
  controls->addStretch();
  layout->addLayout(controls);

  auto* grid = new QGridLayout;
  grid->addWidget(cardBox(tr("Active agents"), agents_, inner), 0, 0);
  grid->addWidget(cardBox(tr("Running tasks"), tasks_, inner), 0, 1);

  auto* pendingBox = new QWidget(inner);
  auto* pl = new QVBoxLayout(pendingBox);
  pl->setContentsMargins(0, 0, 0, 0);
  pl->addWidget(pending_);
  auto* pb = new QHBoxLayout;
  approve_->setAccessibleName(tr("Approve the first waiting request once"));
  deny_->setAccessibleName(tr("Deny the first waiting request"));
  connect(approve_, &QPushButton::clicked, this, &ProjectOverviewPage::approveRequested);
  connect(deny_, &QPushButton::clicked, this, &ProjectOverviewPage::denyRequested);
  pb->addWidget(approve_);
  pb->addWidget(deny_);
  pb->addStretch(1);
  pl->addLayout(pb);
  grid->addWidget(cardBox(tr("Waiting for permission"), pendingBox, inner), 1, 0);

  auto* errorsBox = new QWidget(inner);
  auto* el = new QVBoxLayout(errorsBox);
  el->setContentsMargins(0, 0, 0, 0);
  el->addWidget(errors_);
  auto* timeline = new QPushButton(tr("Open timeline"), errorsBox);
  connect(timeline, &QPushButton::clicked, this, &ProjectOverviewPage::timelineRequested);
  el->addWidget(timeline, 0, Qt::AlignLeft);
  grid->addWidget(cardBox(tr("Errors"), errorsBox, inner), 1, 1);

  auto* artifactsBox = new QWidget(inner);
  auto* al = new QVBoxLayout(artifactsBox);
  al->setContentsMargins(0, 0, 0, 0);
  al->addWidget(artifacts_);
  auto* allArtifacts = new QPushButton(tr("All artifacts"), artifactsBox);
  connect(allArtifacts, &QPushButton::clicked, this, &ProjectOverviewPage::artifactsRequested);
  al->addWidget(allArtifacts, 0, Qt::AlignLeft);
  grid->addWidget(cardBox(tr("Finished artifacts"), artifactsBox, inner), 2, 0);
  grid->addWidget(cardBox(tr("Usage"), usage_, inner), 2, 1);
  grid->addWidget(cardBox(tr("MCP servers and skills"), connections_, inner), 3, 0, 1, 2);
  layout->addLayout(grid);
  layout->addStretch(1);
  scroll->setWidget(inner);
  outer->addWidget(scroll);
  setData({});
}

QLabel* ProjectOverviewPage::card(const QString& objectName) const {
  return findChild<QLabel*>(objectName);
}

void ProjectOverviewPage::setData(const ProjectOverviewData& d) {
  title_->setText(d.description.isEmpty() ? d.name : d.name + QStringLiteral("\n") + d.description);
  QString agentText =
      d.maxAgents > 0 ? tr("%1 of at most %2").arg(d.activeAgents).arg(d.maxAgents) : QString::number(d.activeAgents);
  if (!d.agents.isEmpty()) {
    agentText += QStringLiteral("\n") + d.agents.join(QStringLiteral("\n"));
  }
  agents_->setText(agentText);
  resume_->setVisible(d.schedulerHalted);
  tasks_->setText(d.maxParallelTasks > 0 ? tr("%1 (at most %2 in parallel)").arg(d.runningTasks).arg(d.maxParallelTasks)
                                         : QString::number(d.runningTasks));
  pending_->setText(listOrNone(d.pendingPermissions, tr("Nothing is waiting.")));
  approve_->setEnabled(!d.pendingPermissions.isEmpty());
  deny_->setEnabled(!d.pendingPermissions.isEmpty());
  errors_->setText(listOrNone(d.errors, tr("No errors.")));
  artifacts_->setText(listOrNone(d.artifacts, tr("No artifacts yet.")));
  usage_->setText(tr("Tokens: %1 (limit %2 per agent)\nTool calls: %3\nRun time: %4 min")
                      .arg(d.tokens)
                      .arg(d.maxTokensPerAgent)
                      .arg(d.toolCalls)
                      .arg(d.runtimeSec / 60));
  connections_->setText(tr("MCP servers: %1\nSkills: %2")
                            .arg(d.mcpServers.isEmpty() ? tr("none") : d.mcpServers.join(QStringLiteral(", ")),
                                 d.skills.isEmpty() ? tr("none") : d.skills.join(QStringLiteral(", "))));
}

// ---- ArtifactsPage ----

ArtifactsPage::ArtifactsPage(QWidget* parent)
    : QWidget(parent),
      artifacts_(new QListWidget(this)),
      versions_(new QListWidget(this)),
      provenance_(new QLabel(this)),
      content_(new QPlainTextEdit(this)),
      diff_(new QPushButton(tr("Compare with previous"), this)),
      restore_(new QPushButton(tr("Restore this version"), this)) {
  setObjectName(QStringLiteral("ArtifactsPage"));
  auto* layout = new QHBoxLayout(this);
  auto* split = new QSplitter(Qt::Horizontal, this);
  auto* left = new QWidget(split);
  auto* ll = new QVBoxLayout(left);
  ll->setContentsMargins(0, 0, 0, 0);
  ll->addWidget(new QLabel(tr("Artifacts"), left));
  artifacts_->setAccessibleName(tr("Artifacts"));
  ll->addWidget(artifacts_, 1);
  ll->addWidget(new QLabel(tr("Versions"), left));
  versions_->setAccessibleName(tr("Versions"));
  ll->addWidget(versions_, 1);
  auto* right = new QWidget(split);
  auto* rl = new QVBoxLayout(right);
  rl->setContentsMargins(0, 0, 0, 0);
  provenance_->setWordWrap(true);
  provenance_->setTextFormat(Qt::PlainText);
  provenance_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  rl->addWidget(provenance_);
  content_->setReadOnly(true);
  content_->setAccessibleName(tr("Artifact content"));
  content_->setLineWrapMode(QPlainTextEdit::NoWrap);
  QFont mono(QStringLiteral("monospace"));
  mono.setStyleHint(QFont::Monospace);
  content_->setFont(mono);
  rl->addWidget(content_, 1);
  auto* buttons = new QHBoxLayout;
  buttons->addWidget(diff_);
  buttons->addWidget(restore_);
  buttons->addStretch(1);
  rl->addLayout(buttons);
  split->addWidget(left);
  split->addWidget(right);
  split->setStretchFactor(1, 1);
  layout->addWidget(split);

  connect(artifacts_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* item) {
    if (item != nullptr) {
      currentArtifact_ = item->data(Qt::UserRole).toString();
      versions_->clear();
      versionRows_.clear();
      content_->clear();
      provenance_->clear();
      updateButtons();
      emit artifactSelected(currentArtifact_);
    }
  });
  connect(versions_, &QListWidget::currentRowChanged, this, [this](int row) {
    if (row >= 0 && row < static_cast<int>(versionRows_.size())) {
      const auto& v = versionRows_[static_cast<std::size_t>(row)];
      QString text = tr("v%1 by %2, %3").arg(v.version).arg(v.author, v.created);
      if (v.parentVersion > 0) {
        text += tr(" · from v%1").arg(v.parentVersion);
      }
      if (!v.note.isEmpty()) {
        text += QStringLiteral("\n") + v.note;
      }
      if (!v.provenance.isEmpty()) {
        text += QStringLiteral("\n") + tr("Provenance: %1").arg(v.provenance.join(QStringLiteral("; ")));
      }
      text += QStringLiteral("\nSHA-256 ") + v.sha256;
      provenance_->setText(text);
      emit versionSelected(currentArtifact_, v.version);
    }
    updateButtons();
  });
  connect(diff_, &QPushButton::clicked, this, [this] {
    const int v = currentVersion();
    if (v > 1) {
      emit diffRequested(currentArtifact_, v - 1, v);
    }
  });
  connect(restore_, &QPushButton::clicked, this, [this] {
    if (const int v = currentVersion(); v > 0) {
      emit restoreRequested(currentArtifact_, v);
    }
  });
  updateButtons();
}

int ArtifactsPage::currentVersion() const {
  const int row = versions_->currentRow();
  return row >= 0 && row < static_cast<int>(versionRows_.size()) ? versionRows_[static_cast<std::size_t>(row)].version
                                                                 : 0;
}

void ArtifactsPage::updateButtons() {
  const int v = currentVersion();
  diff_->setEnabled(v > 1);
  // Restoring the newest version would only copy it.
  restore_->setEnabled(v > 0 && !versionRows_.empty() && v != versionRows_.front().version);
}

void ArtifactsPage::setArtifacts(const std::vector<ArtifactRow>& rows) {
  const QString keep = currentArtifact_;
  artifacts_->blockSignals(true);
  artifacts_->clear();
  QListWidgetItem* select = nullptr;
  for (const auto& r : rows) {
    auto* item = new QListWidgetItem(tr("%1 · v%2").arg(r.name).arg(r.currentVersion), artifacts_);
    item->setData(Qt::UserRole, r.id);
    if (r.id == keep) {
      select = item;
    }
  }
  artifacts_->blockSignals(false);
  if (rows.empty()) {
    auto* none =
        new QListWidgetItem(tr("No artifacts yet. Ask the assistant to save results as artifacts."), artifacts_);
    none->setFlags(Qt::NoItemFlags);
  }
  if (select != nullptr) {
    artifacts_->blockSignals(true);
    artifacts_->setCurrentItem(select);
    artifacts_->blockSignals(false);
    emit artifactSelected(keep);
  }
}

void ArtifactsPage::setVersions(const QString& artifactId, const std::vector<ArtifactVersionRow>& rows) {
  if (artifactId != currentArtifact_) {
    return;
  }
  versionRows_ = rows;
  versions_->blockSignals(true);
  versions_->clear();
  for (const auto& v : rows) {
    new QListWidgetItem(tr("v%1 · %2 · %3").arg(v.version).arg(v.author, v.created), versions_);
  }
  versions_->blockSignals(false);
  if (!rows.empty()) {
    versions_->setCurrentRow(0);
  }
  updateButtons();
}

void ArtifactsPage::setContent(const QString& artifactId, int version, const QString& text) {
  if (artifactId == currentArtifact_ && version == currentVersion()) {
    content_->setPlainText(text);
  }
}

void ArtifactsPage::setDiff(const QString& text) {
  content_->setPlainText(text.isEmpty() ? tr("No differences.") : text);
}

void ArtifactsPage::showError(const QString& text) {
  content_->setPlainText(text);
}

// ---- ProjectSettingsPage ----

ProjectSettingsPage::ProjectSettingsPage(QWidget* parent)
    : QWidget(parent),
      name_(new QLineEdit(this)),
      description_(new QLineEdit(this)),
      model_(new QLineEdit(this)),
      folder_(new QLabel(this)),
      instructions_(new QPlainTextEdit(this)),
      template_(new QComboBox(this)),
      trustTainted_(new QCheckBox(tr("Trust tool output in this project (risky actions after untrusted content "
                                     "no longer always ask)"),
                                  this)),
      maxAgents_(spin(1, 64, this)),
      maxParallel_(spin(1, 32, this)),
      maxDepth_(spin(0, 8, this)),
      maxToolCalls_(spin(1, 100000, this)),
      maxMinutes_(spin(1, 24 * 60, this)),
      maxTokensK_(spin(1, 100000, this)),
      rate_(spin(1, 10000, this)),
      skills_(new QListWidget(this)),
      mcp_(new QListWidget(this)),
      folders_(new QListWidget(this)),
      save_(new QPushButton(tr("Save"), this)) {
  setObjectName(QStringLiteral("ProjectSettings"));
  auto* outer = new QVBoxLayout(this);
  auto* scroll = new QScrollArea(this);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  auto* inner = new QWidget(scroll);
  auto* layout = new QVBoxLayout(inner);

  auto* general = new QGroupBox(tr("Project"), inner);
  auto* gf = new QFormLayout(general);
  name_->setMaxLength(200);
  gf->addRow(tr("Name:"), name_);
  gf->addRow(tr("Description:"), description_);
  model_->setPlaceholderText(tr("The app's active model"));
  gf->addRow(tr("Default model:"), model_);
  folder_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  gf->addRow(tr("Folder:"), folder_);
  instructions_->setPlaceholderText(tr("Instructions every chat and agent of this project gets (system context)."));
  instructions_->setAccessibleName(tr("Project instructions"));
  instructions_->setMinimumHeight(90);
  gf->addRow(tr("Instructions:"), instructions_);
  layout->addWidget(general);

  auto* perms = new QGroupBox(tr("Permissions"), inner);
  auto* pf = new QFormLayout(perms);
  template_->addItem(tr("Standard"), QStringLiteral("standard"));
  template_->addItem(tr("Read-only"), QStringLiteral("read-only"));
  template_->addItem(tr("Ask for everything"), QStringLiteral("ask-all"));
  template_->setAccessibleName(tr("Permission template"));
  pf->addRow(tr("Template:"), template_);
  pf->addRow(trustTainted_);
  auto* foldersBox = new QWidget(perms);
  auto* fl = new QVBoxLayout(foldersBox);
  fl->setContentsMargins(0, 0, 0, 0);
  folders_->setAccessibleName(tr("Extra working folders"));
  folders_->setMaximumHeight(90);
  fl->addWidget(folders_);
  auto* fb = new QHBoxLayout;
  auto* addFolder = new QPushButton(tr("Add folder…"), foldersBox);
  auto* removeFolder = new QPushButton(tr("Remove"), foldersBox);
  connect(addFolder, &QPushButton::clicked, this, [this] {
    auto* dlg = new QFileDialog(this, tr("Working folder"));
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setFileMode(QFileDialog::Directory);
    dlg->setOption(QFileDialog::ShowDirsOnly);
    connect(dlg, &QFileDialog::fileSelected, this, [this](const QString& f) {
      if (!f.isEmpty() && folders_->findItems(f, Qt::MatchExactly).isEmpty()) {
        folders_->addItem(f);
      }
    });
    dlg->open();
  });
  connect(removeFolder, &QPushButton::clicked, this, [this] { delete folders_->currentItem(); });
  fb->addWidget(addFolder);
  fb->addWidget(removeFolder);
  fb->addStretch(1);
  fl->addLayout(fb);
  pf->addRow(tr("Working folders:"), foldersBox);
  layout->addWidget(perms);

  auto* limits = new QGroupBox(tr("Limits"), inner);
  auto* lf = new QFormLayout(limits);
  lf->addRow(tr("Agents at once:"), maxAgents_);
  lf->addRow(tr("Parallel tasks:"), maxParallel_);
  lf->addRow(tr("Agent depth:"), maxDepth_);
  lf->addRow(tr("Tool calls per agent:"), maxToolCalls_);
  lf->addRow(tr("Minutes per agent:"), maxMinutes_);
  maxTokensK_->setSuffix(QStringLiteral(" k"));
  lf->addRow(tr("Tokens per agent:"), maxTokensK_);
  rate_->setSuffix(tr(" / min"));
  lf->addRow(tr("Tool calls per minute:"), rate_);
  layout->addWidget(limits);

  auto* tools = new QGroupBox(tr("Skills and MCP servers of this project"), inner);
  auto* tl = new QHBoxLayout(tools);
  auto* sk = new QVBoxLayout;
  sk->addWidget(new QLabel(tr("Skills"), tools));
  skills_->setAccessibleName(tr("Project skills"));
  sk->addWidget(skills_);
  tl->addLayout(sk);
  auto* mc = new QVBoxLayout;
  mc->addWidget(new QLabel(tr("MCP servers"), tools));
  mcp_->setAccessibleName(tr("Project MCP servers"));
  mc->addWidget(mcp_);
  tl->addLayout(mc);
  layout->addWidget(tools);

  auto* buttons = new QHBoxLayout;
  auto* exportButton = new QPushButton(tr("Export project…"), inner);
  connect(exportButton, &QPushButton::clicked, this, [this] { emit exportRequested(id_); });
  buttons->addWidget(exportButton);
  buttons->addStretch(1);
  save_->setDefault(true);
  connect(save_, &QPushButton::clicked, this, [this] { emit saveRequested(data()); });
  buttons->addWidget(save_);
  layout->addLayout(buttons);
  layout->addStretch(1);
  scroll->setWidget(inner);
  outer->addWidget(scroll);
}

void ProjectSettingsPage::setData(const ProjectSettingsData& d) {
  id_ = d.id;
  name_->setText(d.name);
  description_->setText(d.description);
  model_->setText(d.defaultModel);
  folder_->setText(d.folderPath);
  instructions_->setPlainText(d.instructions);
  const int t = template_->findData(d.permissionTemplate);
  template_->setCurrentIndex(t >= 0 ? t : 0);
  trustTainted_->setChecked(d.trustTaintedContext);
  maxAgents_->setValue(d.maxAgents);
  maxParallel_->setValue(d.maxParallelTasks);
  maxDepth_->setValue(d.maxAgentDepth);
  maxToolCalls_->setValue(d.maxToolCallsPerAgent);
  maxMinutes_->setValue(d.maxAgentMinutes);
  maxTokensK_->setValue(d.maxTokensPerAgentK);
  rate_->setValue(d.toolCallsPerMinute);
  skillItems_ = d.skills;
  mcpItems_ = d.mcpServers;
  const auto fill = [](QListWidget* list, const std::vector<ProjectSettingsData::Item>& items, const QString& none) {
    list->clear();
    for (const auto& i : items) {
      auto* item = new QListWidgetItem(i.note.isEmpty() ? i.name : i.name + QStringLiteral(" (") + i.note + u')', list);
      if (i.checkable) {
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
        item->setCheckState(i.enabled ? Qt::Checked : Qt::Unchecked);
      } else {
        item->setFlags(Qt::ItemIsEnabled);
      }
      item->setData(Qt::UserRole, i.name);
    }
    if (items.empty()) {
      auto* item = new QListWidgetItem(none, list);
      item->setFlags(Qt::NoItemFlags);
    }
  };
  fill(skills_, skillItems_, tr("No skills installed."));
  fill(mcp_, mcpItems_, tr("No MCP servers configured."));
  folders_->clear();
  folders_->addItems(d.folders);
}

ProjectSettingsData ProjectSettingsPage::data() const {
  ProjectSettingsData d;
  d.id = id_;
  d.name = name_->text().trimmed();
  d.description = description_->text().trimmed();
  d.defaultModel = model_->text().trimmed();
  d.folderPath = folder_->text();
  d.instructions = instructions_->toPlainText();
  d.permissionTemplate = template_->currentData().toString();
  d.trustTaintedContext = trustTainted_->isChecked();
  d.maxAgents = maxAgents_->value();
  d.maxParallelTasks = maxParallel_->value();
  d.maxAgentDepth = maxDepth_->value();
  d.maxToolCallsPerAgent = maxToolCalls_->value();
  d.maxAgentMinutes = maxMinutes_->value();
  d.maxTokensPerAgentK = maxTokensK_->value();
  d.toolCallsPerMinute = rate_->value();
  const auto read = [](const QListWidget* list, std::vector<ProjectSettingsData::Item> items) {
    for (int r = 0; r < list->count() && r < static_cast<int>(items.size()); ++r) {
      auto& item = items[static_cast<std::size_t>(r)];
      item.enabled = item.checkable ? list->item(r)->checkState() == Qt::Checked : item.enabled;
    }
    return items;
  };
  d.skills = read(skills_, skillItems_);
  d.mcpServers = read(mcp_, mcpItems_);
  for (int r = 0; r < folders_->count(); ++r) {
    d.folders << folders_->item(r)->text();
  }
  return d;
}

}  // namespace od::ui
