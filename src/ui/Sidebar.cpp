#include "od/ui/Sidebar.hpp"

#include <QCheckBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QVBoxLayout>

#include "od/ui/mascot/Mascot.hpp"

namespace od::ui {
namespace {

QLabel* sectionHeader(const QString& text, QWidget* parent) {
  auto* l = new QLabel(text, parent);
  l->setObjectName(QStringLiteral("SectionHeader"));
  return l;
}

// Group headers ("Today", …) are drawn small and muted; chats get a pin marker.
class ChatListDelegate final : public QStyledItemDelegate {
 public:
  using QStyledItemDelegate::QStyledItemDelegate;
  void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
    if (index.data(Sidebar::kIsHeaderRole).toBool()) {
      p->save();
      QFont f = option.font;
      f.setPointSizeF(f.pointSizeF() * 0.85);
      f.setBold(true);
      p->setFont(f);
      p->setPen(option.palette.color(QPalette::Disabled, QPalette::Text));
      p->drawText(option.rect.adjusted(6, 0, 0, 0), Qt::AlignLeft | Qt::AlignBottom, index.data().toString());
      p->restore();
      return;
    }
    QStyledItemDelegate::paint(p, option, index);
  }

 protected:
  void initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const override {
    QStyledItemDelegate::initStyleOption(option, index);
    if (index.data(Sidebar::kPinnedRole).toBool()) {
      option->text.prepend(QStringLiteral("📌 "));
    }
  }

 public:
  [[nodiscard]] QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
    QSize s = QStyledItemDelegate::sizeHint(option, index);
    s.setHeight(index.data(Sidebar::kIsHeaderRole).toBool() ? s.height() + 8 : s.height() + 6);
    return s;
  }
};

}  // namespace

Sidebar::Sidebar(QWidget* parent)
    : QWidget(parent),
      mascot_(new MascotWidget(32, this)),
      newChat_(new QPushButton(tr("New chat"), this)),
      search_(new QLineEdit(this)),
      searchDebounce_(new QTimer(this)),
      chats_(new QListView(this)),
      results_(new QListWidget(this)),
      theme_(new QPushButton(this)) {
  setObjectName(QStringLiteral("Sidebar"));
  setAttribute(Qt::WA_StyledBackground);
  setMinimumWidth(200);
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(8, 8, 8, 8);
  layout->setSpacing(6);

  auto* top = new QHBoxLayout;
  top->addWidget(mascot_);
  auto* name = new QLabel(tr("Orchestra Desk"), this);
  QFont nf = name->font();
  nf.setBold(true);
  name->setFont(nf);
  top->addWidget(name, 1);
  layout->addLayout(top);

  newChat_->setAccessibleName(tr("New chat"));
  newChat_->setToolTip(tr("New chat (Ctrl+N)"));
  connect(newChat_, &QPushButton::clicked, this, &Sidebar::newChatRequested);
  layout->addWidget(newChat_);
  newProject_ = new QPushButton(tr("New project"), this);
  newProject_->setAccessibleName(tr("New project"));
  newProject_->setToolTip(tr("New project (Ctrl+Shift+N)"));
  connect(newProject_, &QPushButton::clicked, this, &Sidebar::newProjectRequested);
  layout->addWidget(newProject_);

  search_->setPlaceholderText(tr("Search chats…"));
  search_->setAccessibleName(tr("Search conversations"));
  search_->setClearButtonEnabled(true);
  layout->addWidget(search_);
  searchDebounce_->setSingleShot(true);
  searchDebounce_->setInterval(150);
  connect(search_, &QLineEdit::textChanged, this, [this](const QString& t) {
    if (t.trimmed().isEmpty()) {
      results_->clear();
      results_->hide();
      chats_->show();
      searchDebounce_->stop();
    } else {
      searchDebounce_->start();
    }
  });
  connect(searchDebounce_, &QTimer::timeout, this, [this] { emit searchRequested(search_->text()); });

  // Projects (spec 5.2.4): always above the chats.
  auto* projectsHeader = new QHBoxLayout;
  projectsHeader->addWidget(sectionHeader(tr("Projects"), this), 1);
  auto* importButton = new QPushButton(tr("Import…"), this);
  importButton->setFlat(true);
  importButton->setAccessibleName(tr("Import project"));
  importButton->setToolTip(tr("Import a project from an .odproj file"));
  connect(importButton, &QPushButton::clicked, this, &Sidebar::importProjectRequested);
  projectsHeader->addWidget(importButton);
  layout->addLayout(projectsHeader);
  projects_ = new QListWidget(this);
  projects_->setObjectName(QStringLiteral("ProjectList"));
  projects_->setAccessibleName(tr("Projects"));
  projects_->setContextMenuPolicy(Qt::CustomContextMenu);
  projects_->setMaximumHeight(160);
  connect(projects_, &QListWidget::itemActivated, this,
          [this](QListWidgetItem* item) { emit projectActivated(item->data(kIdRole).toString()); });
  connect(projects_, &QListWidget::itemClicked, this,
          [this](QListWidgetItem* item) { emit projectActivated(item->data(kIdRole).toString()); });
  connect(projects_, &QListWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
    if (auto* item = projects_->itemAt(pos)) {
      showProjectMenu(item->data(kIdRole).toString(), projects_->viewport()->mapToGlobal(pos));
    }
  });
  layout->addWidget(projects_);
  noProjects_ = new QLabel(tr("No projects yet"), this);
  noProjects_->setEnabled(false);
  layout->addWidget(noProjects_);
  projects_->hide();
  showArchived_ = new QCheckBox(tr("Show archived"), this);
  connect(showArchived_, &QCheckBox::toggled, this, [this] { refillProjects(); });
  layout->addWidget(showArchived_);

  // While a project is open, the chats below are its chats.
  projectBar_ = new QWidget(this);
  auto* bar = new QHBoxLayout(projectBar_);
  bar->setContentsMargins(0, 0, 0, 0);
  projectName_ = new QLabel(projectBar_);
  QFont pf = projectName_->font();
  pf.setBold(true);
  projectName_->setFont(pf);
  bar->addWidget(projectName_, 1);
  auto* closeProject = new QPushButton(tr("Close"), projectBar_);
  closeProject->setAccessibleName(tr("Close project"));
  closeProject->setToolTip(tr("Back to standalone chats"));
  connect(closeProject, &QPushButton::clicked, this, &Sidebar::projectCloseRequested);
  bar->addWidget(closeProject);
  projectBar_->hide();
  layout->addWidget(projectBar_);

  chatsHeader_ = sectionHeader(tr("Chats"), this);
  layout->addWidget(chatsHeader_);
  chats_->setObjectName(QStringLiteral("ChatList"));
  chats_->setAccessibleName(tr("Chats"));
  chats_->setItemDelegate(new ChatListDelegate(chats_));
  chats_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  chats_->setContextMenuPolicy(Qt::CustomContextMenu);
  chats_->setUniformItemSizes(false);
  connect(chats_, &QListView::customContextMenuRequested, this, &Sidebar::showContextMenu);
  connect(chats_, &QListView::activated, this, [this](const QModelIndex& i) {
    if (!i.data(kIsHeaderRole).toBool()) {
      emit conversationActivated(i.data(kIdRole).toString());
    }
  });
  connect(chats_, &QListView::clicked, this, [this](const QModelIndex& i) {
    if (!i.data(kIsHeaderRole).toBool()) {
      emit conversationActivated(i.data(kIdRole).toString());
    }
  });
  layout->addWidget(chats_, 1);

  results_->setObjectName(QStringLiteral("SearchResults"));
  results_->setAccessibleName(tr("Search results"));
  results_->setWordWrap(true);
  results_->hide();
  connect(results_, &QListWidget::itemActivated, this,
          [this](QListWidgetItem* item) { emit conversationActivated(item->data(kIdRole).toString()); });
  connect(results_, &QListWidget::itemClicked, this,
          [this](QListWidgetItem* item) { emit conversationActivated(item->data(kIdRole).toString()); });
  layout->addWidget(results_, 1);

  auto* footer = new QHBoxLayout;
  auto* settingsButton = new QPushButton(tr("Settings"), this);
  settingsButton->setAccessibleName(tr("Settings"));
  settingsButton->setToolTip(tr("Settings (Ctrl+,)"));
  connect(settingsButton, &QPushButton::clicked, this, &Sidebar::settingsRequested);
  footer->addWidget(settingsButton);
  auto* skills = new QPushButton(tr("Skills"), this);
  skills->setAccessibleName(tr("Skills"));
  skills->setToolTip(tr("Installed skills, imports and versions"));
  connect(skills, &QPushButton::clicked, this, &Sidebar::skillsRequested);
  footer->addWidget(skills);
  auto* mcp = new QPushButton(tr("MCP"), this);
  mcp->setAccessibleName(tr("MCP servers"));
  mcp->setToolTip(tr("MCP servers and their log"));
  connect(mcp, &QPushButton::clicked, this, &Sidebar::mcpRequested);
  footer->addWidget(mcp);
  theme_->setText(QStringLiteral("◐"));
  theme_->setAccessibleName(tr("Toggle light/dark theme"));
  theme_->setToolTip(tr("Toggle light/dark theme"));
  connect(theme_, &QPushButton::clicked, this, &Sidebar::themeToggleRequested);
  footer->addWidget(theme_);
  layout->addLayout(footer);
}

void Sidebar::setConversationModel(QAbstractItemModel* model) {
  chats_->setModel(model);
}

void Sidebar::selectConversation(const QString& id) {
  auto* m = chats_->model();
  if (m == nullptr) {
    return;
  }
  for (int r = 0; r < m->rowCount(); ++r) {
    const QModelIndex i = m->index(r, 0);
    if (!id.isEmpty() && i.data(kIdRole).toString() == id) {
      chats_->setCurrentIndex(i);
      return;
    }
  }
  chats_->clearSelection();
}

void Sidebar::setSearchResults(const QString& query, const std::vector<core::chat::SearchHit>& hits) {
  if (query != search_->text()) {
    return;  // stale result
  }
  results_->clear();
  for (const auto& h : hits) {
    QString text = QString::fromStdString(h.conversationTitle);
    if (h.messageId) {
      text += u'\n' + QString::fromStdString(h.snippet);
    }
    auto* item = new QListWidgetItem(text, results_);
    item->setData(kIdRole, QString::fromStdString(h.conversationId));
  }
  if (hits.empty()) {
    auto* none = new QListWidgetItem(tr("No results"), results_);
    none->setFlags(Qt::NoItemFlags);
  }
  chats_->hide();
  results_->show();
}

void Sidebar::setProjects(const std::vector<ProjectRow>& projects) {
  projectRows_ = projects;
  refillProjects();
}

void Sidebar::refillProjects() {
  static const QHash<QString, QString> kIcons{{QStringLiteral("running"), QStringLiteral("▶ ")},
                                              {QStringLiteral("waiting"), QStringLiteral("⏳ ")},
                                              {QStringLiteral("error"), QStringLiteral("⚠ ")},
                                              {QStringLiteral("idle"), QStringLiteral("○ ")}};
  static const QHash<QString, QString> kStatusNames{{QStringLiteral("running"), tr("running")},
                                                    {QStringLiteral("waiting"), tr("waiting for permission")},
                                                    {QStringLiteral("error"), tr("error")},
                                                    {QStringLiteral("idle"), tr("idle")}};
  projects_->clear();
  for (const auto& p : projectRows_) {
    if (p.archived && !showArchived_->isChecked()) {
      continue;
    }
    auto* item = new QListWidgetItem(
        kIcons.value(p.status, QStringLiteral("○ ")) + p.name + (p.archived ? tr(" (archived)") : QString()),
        projects_);
    item->setData(kIdRole, p.id);
    item->setToolTip(kStatusNames.value(p.status, p.status));
    item->setData(Qt::AccessibleTextRole, p.name + QStringLiteral(", ") + kStatusNames.value(p.status, p.status));
    if (p.id == activeProject_) {
      projects_->setCurrentItem(item);
    }
  }
  projects_->setVisible(projects_->count() > 0);
  noProjects_->setVisible(projects_->count() == 0);
}

void Sidebar::setActiveProject(const QString& id, const QString& name) {
  activeProject_ = id;
  projectBar_->setVisible(!id.isEmpty());
  projectName_->setText(tr("Project: %1").arg(name));
  chatsHeader_->setText(id.isEmpty() ? tr("Chats") : tr("Chats in %1").arg(name));
  search_->setPlaceholderText(id.isEmpty() ? tr("Search chats…") : tr("Search this project…"));
  refillProjects();
}

void Sidebar::showProjectMenu(const QString& id, const QPoint& globalPos) {
  const auto it =
      std::find_if(projectRows_.begin(), projectRows_.end(), [&](const ProjectRow& r) { return r.id == id; });
  if (it == projectRows_.end()) {
    return;
  }
  const ProjectRow row = *it;
  auto* menu = new QMenu(this);
  menu->setAttribute(Qt::WA_DeleteOnClose);
  menu->addAction(tr("Open"), this, [this, id] { emit projectActivated(id); });
  menu->addAction(tr("Rename…"), this, [this, row] {
    auto* dlg = new QInputDialog(this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setWindowTitle(tr("Rename project"));
    dlg->setLabelText(tr("New name:"));
    dlg->setTextValue(row.name);
    connect(dlg, &QInputDialog::textValueSelected, this, [this, id = row.id](const QString& t) {
      if (!t.trimmed().isEmpty()) {
        emit projectRenameRequested(id, t.trimmed());
      }
    });
    dlg->open();
  });
  menu->addAction(row.archived ? tr("Restore") : tr("Archive"), this,
                  [this, id, archived = row.archived] { emit projectArchiveRequested(id, !archived); });
  menu->addAction(tr("Export…"), this, [this, id] { emit projectExportRequested(id); });
  menu->addAction(tr("Project settings"), this, [this, id] { emit projectSettingsRequested(id); });
  menu->addSeparator();
  menu->addAction(tr("Delete…"), this, [this, row] { askDeleteProject(row.id, row.name); });
  menu->popup(globalPos);
}

void Sidebar::askDeleteProject(const QString& id, const QString& name) {
  // Two confirmations (spec 9.1); the folder goes to the trash, so it can still be recovered.
  auto* first = new QMessageBox(QMessageBox::Warning, tr("Delete project"),
                                tr("Delete the project \"%1\"? Its folder, chats, artifacts and audit log move to "
                                   "the trash.")
                                    .arg(name),
                                QMessageBox::Cancel | QMessageBox::Yes, this);
  first->setAttribute(Qt::WA_DeleteOnClose);
  first->setDefaultButton(QMessageBox::Cancel);
  first->button(QMessageBox::Yes)->setText(tr("Continue"));
  first->setObjectName(QStringLiteral("DeleteProjectFirst"));
  connect(first, &QMessageBox::finished, this, [this, id, name](int result) {
    if (result != QMessageBox::Yes) {
      return;
    }
    auto* second = new QMessageBox(QMessageBox::Critical, tr("Delete project"),
                                   tr("Really delete \"%1\"? Running agents of the project stop.").arg(name),
                                   QMessageBox::Cancel | QMessageBox::Yes, this);
    second->setAttribute(Qt::WA_DeleteOnClose);
    second->setDefaultButton(QMessageBox::Cancel);
    second->button(QMessageBox::Yes)->setText(tr("Delete"));
    second->setObjectName(QStringLiteral("DeleteProjectSecond"));
    connect(second, &QMessageBox::finished, this, [this, id](int r) {
      if (r == QMessageBox::Yes) {
        emit projectDeleteRequested(id);
      }
    });
    second->open();
  });
  first->open();
}

void Sidebar::showContextMenu(const QPoint& pos) {
  const QModelIndex i = chats_->indexAt(pos);
  if (!i.isValid() || i.data(kIsHeaderRole).toBool()) {
    return;
  }
  const QString id = i.data(kIdRole).toString();
  const QString title = i.data().toString();
  const bool pinned = i.data(kPinnedRole).toBool();
  QMenu menu(this);
  menu.addAction(tr("Open"), this, [this, id] { emit conversationActivated(id); });
  menu.addAction(tr("Rename…"), this, [this, id, title] { askRename(id, title); });
  menu.addAction(pinned ? tr("Unpin") : tr("Pin"), this, [this, id, pinned] { emit pinRequested(id, !pinned); });
  menu.addSeparator();
  menu.addAction(tr("Delete…"), this, [this, id, title] { askDelete(id, title); });
  menu.exec(chats_->viewport()->mapToGlobal(pos));
}

void Sidebar::askRename(const QString& id, const QString& current) {
  auto* dlg = new QInputDialog(this);
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  dlg->setWindowTitle(tr("Rename chat"));
  dlg->setLabelText(tr("New name:"));
  dlg->setTextValue(current);
  connect(dlg, &QInputDialog::textValueSelected, this, [this, id](const QString& t) { emit renameRequested(id, t); });
  dlg->open();  // non-blocking (spec 5.10.1)
}

void Sidebar::askDelete(const QString& id, const QString& title) {
  auto* box =
      new QMessageBox(QMessageBox::Warning, tr("Delete chat"), tr("Delete \"%1\"? This cannot be undone.").arg(title),
                      QMessageBox::Cancel | QMessageBox::Yes, this);
  box->setAttribute(Qt::WA_DeleteOnClose);
  box->setDefaultButton(QMessageBox::Cancel);
  box->button(QMessageBox::Yes)->setText(tr("Delete"));
  connect(box, &QMessageBox::finished, this, [this, id](int result) {
    if (result == QMessageBox::Yes) {
      emit deleteRequested(id);
    }
  });
  box->open();
}

}  // namespace od::ui
