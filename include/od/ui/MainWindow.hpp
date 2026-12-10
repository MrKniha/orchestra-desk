#pragma once

#include <QMainWindow>

#include "od/ui/mascot/Mascot.hpp"
#include "od/ui/theme/Theme.hpp"

class QAbstractItemModel;
class QLabel;
class QPushButton;
class QSplitter;
class QStackedWidget;
class QTabBar;
class QTabWidget;
class QWidget;

namespace od::ui {

class ActivityPanel;
class AgentDetailPanel;
class AgentsPage;
class TaskBoardView;
class ArtifactsPage;
class McpPanel;
class ProjectOverviewPage;
class ProjectSettingsPage;
class ChatView;
class Composer;
class MascotWidget;
class Sidebar;

// Main window (spec 5.1): sidebar | center (chat) | right panel tabs, plus status bar.
// Knows nothing about storage: the app layer wires models and signals (src/app/Shell.cpp).
class MainWindow final : public QMainWindow {
  Q_OBJECT

 public:
  explicit MainWindow(QWidget* parent = nullptr);

  void setConversationModel(QAbstractItemModel* model);
  void setChatModel(QAbstractItemModel* model);
  void setTokens(const DesignTokens& tokens);
  void showEmptyState(bool empty);
  void setModelLabel(const QString& text);
  void setPendingPermissions(int count);  // status bar counter, hidden at 0
  [[nodiscard]] ActivityPanel* activityPanel() const noexcept { return activity_; }
  [[nodiscard]] McpPanel* mcpPanel() const noexcept { return mcp_; }
  void setMcpStatus(int connected, int total);  // status bar "MCP x/y", hidden without servers
  [[nodiscard]] QPushButton* mcpStatusButton() const noexcept { return mcpStatus_; }
  void showMcpPanel();
  [[nodiscard]] QPushButton* pendingPermissionsButton() const noexcept { return pending_; }
  void setAssistantState(MascotState state);                   // status bar and sidebar mascot
  void showNotice(const QString& text, int timeoutMs = 8000);  // status bar message

  [[nodiscard]] QSplitter* splitter() const noexcept { return splitter_; }
  [[nodiscard]] Sidebar* sidebar() const noexcept { return sidebar_; }
  [[nodiscard]] ChatView* chatView() const noexcept { return chatView_; }
  [[nodiscard]] Composer* composer() const noexcept { return composer_; }
  [[nodiscard]] QTabWidget* rightPanel() const noexcept { return rightPanel_; }
  [[nodiscard]] QPushButton* killSwitchButton() const noexcept { return killSwitch_; }
  [[nodiscard]] QWidget* emptyState() const noexcept { return emptyState_; }
  [[nodiscard]] MascotWidget* bigMascot() const noexcept { return bigMascot_; }

  // Spec 5.8: with a project open, the center gets tabs Chat, Overview, Agents, Tasks, Artifacts, Settings.
  enum ProjectTab : int { ChatTab = 0, OverviewTab, AgentsTab, TasksTab, ArtifactsTab, SettingsTab };
  void showProject(const QString& name);  // empty name = no project (tabs hidden, chat shown)
  void showProjectTab(ProjectTab tab);
  [[nodiscard]] QTabBar* projectTabs() const noexcept { return projectTabs_; }
  [[nodiscard]] ProjectOverviewPage* overviewPage() const noexcept { return overview_; }
  [[nodiscard]] ArtifactsPage* artifactsPage() const noexcept { return artifacts_; }
  [[nodiscard]] ProjectSettingsPage* projectSettingsPage() const noexcept { return projectSettings_; }
  [[nodiscard]] AgentsPage* agentsPage() const noexcept { return agents_; }
  [[nodiscard]] TaskBoardView* taskBoard() const noexcept { return tasks_; }
  [[nodiscard]] AgentDetailPanel* agentDetail() const noexcept { return agentDetail_; }
  void showAgentDetail();
  // Status bar "Agents a/limit · tasks n" (spec 5.6); hidden while no project limits it (limit 0).
  void setAgentStatus(int active, int limit, int runningTasks);

 public slots:
  void toggleRightPanel();

 signals:
  void killSwitchRequested();
  void newChatRequested();
  void settingsRequested();
  void skillsRequested();
  void pendingPermissionsClicked();
  void newProjectRequested();
  void projectTabChanged(int tab);

 private:
  QWidget* buildEmptyState();

  QSplitter* splitter_ = nullptr;
  Sidebar* sidebar_ = nullptr;
  QStackedWidget* centerStack_ = nullptr;
  QWidget* emptyState_ = nullptr;
  MascotWidget* bigMascot_ = nullptr;
  ChatView* chatView_ = nullptr;
  Composer* composer_ = nullptr;
  QTabWidget* rightPanel_ = nullptr;
  QPushButton* killSwitch_ = nullptr;
  MascotWidget* statusMascot_ = nullptr;
  QLabel* modelLabel_ = nullptr;
  QPushButton* pending_ = nullptr;
  ActivityPanel* activity_ = nullptr;
  McpPanel* mcp_ = nullptr;
  QPushButton* mcpStatus_ = nullptr;
  QTabBar* projectTabs_ = nullptr;
  QStackedWidget* projectStack_ = nullptr;
  ProjectOverviewPage* overview_ = nullptr;
  ArtifactsPage* artifacts_ = nullptr;
  ProjectSettingsPage* projectSettings_ = nullptr;
  AgentsPage* agents_ = nullptr;
  TaskBoardView* tasks_ = nullptr;
  AgentDetailPanel* agentDetail_ = nullptr;
  QLabel* agentStatus_ = nullptr;
};

}  // namespace od::ui
