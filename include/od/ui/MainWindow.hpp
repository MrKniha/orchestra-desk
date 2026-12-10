#pragma once

#include <QMainWindow>

#include "od/ui/mascot/Mascot.hpp"
#include "od/ui/theme/Theme.hpp"

class QAbstractItemModel;
class QLabel;
class QPushButton;
class QSplitter;
class QStackedWidget;
class QTabWidget;
class QWidget;

namespace od::ui {

class ActivityPanel;
class McpPanel;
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

 public slots:
  void toggleRightPanel();

 signals:
  void killSwitchRequested();
  void newChatRequested();
  void settingsRequested();
  void skillsRequested();
  void pendingPermissionsClicked();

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
};

}  // namespace od::ui
