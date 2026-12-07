#include "od/ui/MainWindow.hpp"

#include <QAction>
#include <QKeySequence>
#include <QLabel>
#include <QPushButton>
#include <QSplitter>
#include <QStatusBar>
#include <QTabWidget>
#include <QVBoxLayout>

namespace od::ui {
namespace {

QWidget* placeholder(const QString& text, QWidget* parent) {
  auto* label = new QLabel(text, parent);
  label->setAlignment(Qt::AlignCenter);
  label->setWordWrap(true);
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

  sidebar_ = new QWidget(splitter_);
  sidebar_->setObjectName(QStringLiteral("Sidebar"));
  auto* sideLayout = new QVBoxLayout(sidebar_);
  auto* newChat = new QPushButton(tr("New chat"), sidebar_);
  newChat->setAccessibleName(tr("New chat"));
  newChat->setEnabled(false);  // M2
  sideLayout->addWidget(newChat);
  sideLayout->addWidget(placeholder(tr("Projects and chats arrive in M2/M7."), sidebar_), 1);

  center_ = new QTabWidget(splitter_);
  center_->setObjectName(QStringLiteral("CenterPanel"));
  center_->addTab(placeholder(tr("Chat arrives in M2."), center_), tr("Chat"));

  rightPanel_ = new QTabWidget(splitter_);
  rightPanel_->setObjectName(QStringLiteral("RightPanel"));
  rightPanel_->addTab(placeholder(tr("Activity timeline arrives in M4."), rightPanel_), tr("Activity"));
  rightPanel_->addTab(placeholder(tr("Artifacts arrive in M7."), rightPanel_), tr("Artifacts"));
  rightPanel_->addTab(placeholder(tr("Agent detail arrives in M9."), rightPanel_), tr("Agent detail"));
  rightPanel_->addTab(placeholder(tr("MCP log arrives in M5."), rightPanel_), tr("MCP log"));

  splitter_->setStretchFactor(0, 0);
  splitter_->setStretchFactor(1, 1);
  splitter_->setStretchFactor(2, 0);
  splitter_->setSizes({260, 700, 320});
  setCentralWidget(splitter_);

  auto* toggleRight = new QAction(tr("Toggle right panel"), this);
  toggleRight->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Period));
  toggleRight->setShortcutContext(Qt::ApplicationShortcut);
  connect(toggleRight, &QAction::triggered, this, &MainWindow::toggleRightPanel);
  addAction(toggleRight);

  killSwitch_ = new QPushButton(QStringLiteral("⛔ ") + tr("Kill switch"), this);
  killSwitch_->setObjectName(QStringLiteral("KillSwitch"));
  killSwitch_->setAccessibleName(tr("Kill switch"));
  killSwitch_->setAccessibleDescription(tr("Immediately stops all agents, processes and requests"));
  killSwitch_->setStyleSheet(QStringLiteral("QPushButton#KillSwitch { background:#c62828; color:white; }"));
  killSwitch_->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_K));
  connect(killSwitch_, &QPushButton::clicked, this, &MainWindow::killSwitchRequested);
  statusBar()->addWidget(new QLabel(tr("No model connected"), this), 1);
  statusBar()->addPermanentWidget(killSwitch_);
}

void MainWindow::toggleRightPanel() {
  rightPanel_->setVisible(!rightPanel_->isVisible());
}

}  // namespace od::ui
