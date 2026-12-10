#include "od/ui/MainWindow.hpp"

#include <QAction>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSplitter>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QVBoxLayout>

#include "od/ui/Sidebar.hpp"
#include "od/ui/activity/ActivityPanel.hpp"
#include "od/ui/agents/AgentViews.hpp"
#include "od/ui/chat/ChatView.hpp"
#include "od/ui/chat/Composer.hpp"
#include "od/ui/mascot/Mascot.hpp"
#include "od/ui/mcp/McpPanel.hpp"
#include "od/ui/projects/ProjectPages.hpp"

namespace od::ui {
namespace {

QWidget* placeholder(const QString& text, QWidget* parent) {
  auto* label = new QLabel(text, parent);
  label->setAlignment(Qt::AlignCenter);
  label->setWordWrap(true);
  label->setEnabled(false);
  return label;
}

}  // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
  setObjectName(QStringLiteral("MainWindow"));
  setWindowTitle(tr("Orchestra Desk"));
  resize(1280, 800);

  splitter_ = new QSplitter(Qt::Horizontal, this);
  splitter_->setObjectName(QStringLiteral("MainSplitter"));
  splitter_->setChildrenCollapsible(false);

  sidebar_ = new Sidebar(splitter_);
  connect(sidebar_, &Sidebar::newChatRequested, this, &MainWindow::newChatRequested);

  auto* center = new QWidget(splitter_);
  center->setObjectName(QStringLiteral("CenterPanel"));
  auto* centerLayout = new QVBoxLayout(center);
  centerLayout->setContentsMargins(0, 0, 0, 0);
  centerLayout->setSpacing(0);
  projectTabs_ = new QTabBar(center);
  projectTabs_->setObjectName(QStringLiteral("ProjectTabs"));
  projectTabs_->setAccessibleName(tr("Project views"));
  projectTabs_->setExpanding(false);
  projectTabs_->setDrawBase(true);
  for (const auto& t : {tr("Chat"), tr("Overview"), tr("Agents (graph)"), tr("Tasks (board)"), tr("Artifacts"),
                        tr("Project settings")}) {
    projectTabs_->addTab(t);
  }
  projectTabs_->hide();
  centerLayout->addWidget(projectTabs_);
  projectStack_ = new QStackedWidget(center);
  auto* chatPage = new QWidget(projectStack_);
  auto* chatLayout = new QVBoxLayout(chatPage);
  chatLayout->setContentsMargins(0, 0, 0, 0);
  chatLayout->setSpacing(0);
  centerStack_ = new QStackedWidget(chatPage);
  emptyState_ = buildEmptyState();
  chatView_ = new ChatView(centerStack_);
  centerStack_->addWidget(emptyState_);
  centerStack_->addWidget(chatView_);
  composer_ = new Composer(chatPage);
  chatLayout->addWidget(centerStack_, 1);
  chatLayout->addWidget(composer_);
  projectStack_->addWidget(chatPage);
  overview_ = new ProjectOverviewPage(projectStack_);
  projectStack_->addWidget(overview_);
  agents_ = new AgentsPage(projectStack_);
  projectStack_->addWidget(agents_);
  tasks_ = new TaskBoardView(projectStack_);
  projectStack_->addWidget(tasks_);
  artifacts_ = new ArtifactsPage(projectStack_);
  projectStack_->addWidget(artifacts_);
  projectSettings_ = new ProjectSettingsPage(projectStack_);
  projectStack_->addWidget(projectSettings_);
  centerLayout->addWidget(projectStack_, 1);
  connect(projectTabs_, &QTabBar::currentChanged, this, [this](int i) {
    projectStack_->setCurrentIndex(i);
    emit projectTabChanged(i);
  });
  connect(overview_, &ProjectOverviewPage::artifactsRequested, this, [this] { showProjectTab(ArtifactsTab); });
  connect(overview_, &ProjectOverviewPage::timelineRequested, this, [this] {
    rightPanel_->show();
    rightPanel_->setCurrentWidget(activity_);
  });
  connect(chatView_, &ChatView::editRequested, this, [this](const QString& id, const QString& text) {
    composer_->setEditing(id);
    composer_->setText(text);
  });

  rightPanel_ = new QTabWidget(splitter_);
  rightPanel_->setObjectName(QStringLiteral("RightPanel"));
  activity_ = new ActivityPanel(rightPanel_);
  rightPanel_->addTab(activity_, tr("Activity"));
  rightPanel_->addTab(
      placeholder(tr("Open a project to see its versioned artifacts in its Artifacts tab."), rightPanel_),
      tr("Artifacts"));
  agentDetail_ = new AgentDetailPanel(rightPanel_);
  rightPanel_->addTab(agentDetail_, tr("Agent detail"));
  mcp_ = new McpPanel(rightPanel_);
  rightPanel_->addTab(mcp_, tr("MCP"));

  splitter_->setStretchFactor(0, 0);
  splitter_->setStretchFactor(1, 1);
  splitter_->setStretchFactor(2, 0);
  splitter_->setSizes({260, 700, 320});
  setCentralWidget(splitter_);

  auto* newChat = new QAction(tr("New chat"), this);
  newChat->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_N));
  connect(newChat, &QAction::triggered, this, &MainWindow::newChatRequested);
  addAction(newChat);

  auto* newProject = new QAction(tr("New project"), this);
  newProject->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N));
  connect(newProject, &QAction::triggered, this, &MainWindow::newProjectRequested);
  addAction(newProject);
  connect(sidebar_, &Sidebar::newProjectRequested, this, &MainWindow::newProjectRequested);

  auto* toggleRight = new QAction(tr("Toggle right panel"), this);
  toggleRight->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Period));
  toggleRight->setShortcutContext(Qt::ApplicationShortcut);
  connect(toggleRight, &QAction::triggered, this, &MainWindow::toggleRightPanel);
  addAction(toggleRight);

  auto* settings = new QAction(tr("Settings"), this);
  settings->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Comma));
  connect(settings, &QAction::triggered, this, &MainWindow::settingsRequested);
  addAction(settings);
  connect(sidebar_, &Sidebar::settingsRequested, this, &MainWindow::settingsRequested);
  connect(sidebar_, &Sidebar::skillsRequested, this, &MainWindow::skillsRequested);
  connect(sidebar_, &Sidebar::mcpRequested, this, &MainWindow::showMcpPanel);

  auto* focusSearch = new QAction(tr("Search"), this);
  focusSearch->setShortcut(QKeySequence::Find);
  connect(focusSearch, &QAction::triggered, this, [this] { sidebar_->searchField()->setFocus(); });
  addAction(focusSearch);

  statusMascot_ = new MascotWidget(18, this);
  modelLabel_ = new QLabel(tr("No model connected"), this);
  killSwitch_ = new QPushButton(QStringLiteral("⛔ ") + tr("Kill switch"), this);
  killSwitch_->setObjectName(QStringLiteral("KillSwitch"));
  killSwitch_->setAccessibleName(tr("Kill switch"));
  killSwitch_->setAccessibleDescription(tr("Immediately stops all agents, processes and requests"));
  killSwitch_->setToolTip(tr("Kill switch (Ctrl+Shift+K)"));
  auto* kill = new QAction(tr("Kill switch"), this);
  kill->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_K));
  kill->setShortcutContext(Qt::ApplicationShortcut);
  connect(kill, &QAction::triggered, this, &MainWindow::killSwitchRequested);
  addAction(kill);
  connect(killSwitch_, &QPushButton::clicked, this, &MainWindow::killSwitchRequested);
  statusBar()->addWidget(statusMascot_);
  statusBar()->addWidget(modelLabel_, 1);
  pending_ = new QPushButton(this);
  pending_->setObjectName(QStringLiteral("PendingPermissions"));
  pending_->setFlat(true);
  pending_->setVisible(false);
  connect(pending_, &QPushButton::clicked, this, &MainWindow::pendingPermissionsClicked);
  agentStatus_ = new QLabel(this);
  agentStatus_->setObjectName(QStringLiteral("AgentStatus"));
  agentStatus_->setVisible(false);
  statusBar()->addPermanentWidget(agentStatus_);
  statusBar()->addPermanentWidget(pending_);
  mcpStatus_ = new QPushButton(this);
  mcpStatus_->setObjectName(QStringLiteral("McpStatus"));
  mcpStatus_->setFlat(true);
  mcpStatus_->setVisible(false);
  connect(mcpStatus_, &QPushButton::clicked, this, &MainWindow::showMcpPanel);
  statusBar()->addPermanentWidget(mcpStatus_);
  statusBar()->addPermanentWidget(killSwitch_);

  setTabOrder(sidebar_->newChatButton(), sidebar_->searchField());
  setTabOrder(sidebar_->searchField(), composer_->editor());
  showEmptyState(true);
}

QWidget* MainWindow::buildEmptyState() {
  auto* w = new QWidget(centerStack_);
  w->setObjectName(QStringLiteral("EmptyState"));
  auto* layout = new QVBoxLayout(w);
  layout->addStretch(2);
  bigMascot_ = new MascotWidget(128, w);
  layout->addWidget(bigMascot_, 0, Qt::AlignHCenter);
  auto* title = new QLabel(tr("How can I help you today?"), w);
  QFont f = title->font();
  f.setPointSizeF(f.pointSizeF() * 1.5);
  title->setFont(f);
  layout->addWidget(title, 0, Qt::AlignHCenter);
  auto* suggestions = new QVBoxLayout;
  for (const QString& s : {tr("Explain a piece of code step by step"), tr("Draft a short project plan"),
                           tr("Summarise the key points of a document")}) {
    auto* b = new QPushButton(s, w);
    b->setAccessibleName(s);
    connect(b, &QPushButton::clicked, this, [this, s] { composer_->setText(s); });
    suggestions->addWidget(b);
  }
  layout->addLayout(suggestions);
  layout->setAlignment(suggestions, Qt::AlignHCenter);
  layout->addStretch(3);
  return w;
}

void MainWindow::setConversationModel(QAbstractItemModel* model) {
  sidebar_->setConversationModel(model);
}

void MainWindow::setChatModel(QAbstractItemModel* model) {
  chatView_->setModel(model);
}

void MainWindow::setTokens(const DesignTokens& tokens) {
  chatView_->setTokens(tokens);
  agents_->graph()->setTokens(tokens);
  for (auto* m : {sidebar_->mascot(), bigMascot_, statusMascot_}) {
    m->setTokens(tokens);
  }
}

void MainWindow::setPendingPermissions(int count) {
  pending_->setText(tr("%n waiting for approval", nullptr, count));
  pending_->setAccessibleName(pending_->text());
  pending_->setVisible(count > 0);
}

void MainWindow::setAgentStatus(int active, int limit, int runningTasks) {
  agentStatus_->setText(tr("Agents %1/%2 · tasks %3").arg(active).arg(limit).arg(runningTasks));
  agentStatus_->setAccessibleName(agentStatus_->text());
  agentStatus_->setVisible(limit > 0);
}

void MainWindow::showAgentDetail() {
  rightPanel_->show();
  rightPanel_->setCurrentWidget(agentDetail_);
}

void MainWindow::setModelLabel(const QString& text) {
  modelLabel_->setText(text);
  modelLabel_->setAccessibleName(tr("Model: %1").arg(text));
}

void MainWindow::setAssistantState(MascotState state) {
  for (auto* m : {statusMascot_, sidebar_->mascot()}) {
    m->animator().setState(state);
  }
}

void MainWindow::showNotice(const QString& text, int timeoutMs) {
  statusBar()->showMessage(text, timeoutMs);
}

void MainWindow::showProject(const QString& name) {
  projectTabs_->setVisible(!name.isEmpty());
  setWindowTitle(name.isEmpty() ? tr("Orchestra Desk") : tr("%1 – Orchestra Desk").arg(name));
  showProjectTab(ChatTab);
}

void MainWindow::showProjectTab(ProjectTab tab) {
  projectTabs_->setCurrentIndex(tab);
  projectStack_->setCurrentIndex(tab);
}

void MainWindow::showEmptyState(bool empty) {
  centerStack_->setCurrentWidget(empty ? emptyState_ : chatView_);
}

void MainWindow::toggleRightPanel() {
  rightPanel_->setVisible(!rightPanel_->isVisible());
}

void MainWindow::setMcpStatus(int connected, int total) {
  mcpStatus_->setVisible(total > 0);
  mcpStatus_->setText(QStringLiteral("MCP %1/%2").arg(connected).arg(total));
  mcpStatus_->setAccessibleName(tr("%1 of %2 MCP servers connected").arg(connected).arg(total));
}

void MainWindow::showMcpPanel() {
  if (!rightPanel_->isVisible()) {
    toggleRightPanel();
  }
  rightPanel_->setCurrentWidget(mcp_);
}

}  // namespace od::ui
