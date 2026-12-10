#pragma once

#include <functional>
#include <memory>

#include <nlohmann/json_fwd.hpp>

#include <QObject>

#include "od/ui/mascot/Mascot.hpp"

class QTimer;

namespace od::core::projects {
struct ProjectInfo;
}
namespace od::core::tools {
class ITool;
}
namespace od::ui {
struct ProjectSettingsData;
class MainWindow;
class PermissionPrompter;
class ThemeManager;
}  // namespace od::ui

namespace od::app {

class ActivityModel;
class AgentManager;
class AppContext;
class IHandoffApprover;
class IUserAsker;
class ChatController;
class ProviderService;
class UiWatchdog;
class UpdateManager;
struct ProjectSession;

// Composes the UI with the app-layer controllers (the only place ui and app meet).
class Shell final : public QObject {
  Q_OBJECT

 public:
  explicit Shell(AppContext& context, QObject* parent = nullptr);
  ~Shell() override;

  [[nodiscard]] ui::MainWindow& window() noexcept { return *window_; }
  [[nodiscard]] ChatController& chat() noexcept { return *chat_; }
  [[nodiscard]] ui::ThemeManager& theme() noexcept { return *theme_; }
  [[nodiscard]] ProviderService& providers() noexcept { return *providers_; }
  [[nodiscard]] UpdateManager& updates() noexcept { return *updates_; }
  void openOnboarding();
  void checkForUpdates();  // shows the update dialog when something newer exists
  [[nodiscard]] bool agentsRunning();
  void openSettings();
  void openSkills();
  // Projects (M7).
  void newProject();
  void openProject(const QString& id);
  void closeProject();
  void exportProject(const QString& id);
  void exportProjectTo(const QString& id, const QString& file);
  void importProject();
  void importProjectFrom(const QString& file);
  void deleteProject(const QString& id);
  [[nodiscard]] const std::shared_ptr<ProjectSession>& activeProject() const noexcept { return active_; }
  // Tools offered outside projects (no artifact.save).
  [[nodiscard]] static std::function<bool(const core::tools::ITool&)> globalToolFilter();

  void show();

 signals:
  void projectExported(const QString& file);
  void projectImported(const QString& id);

 private:
  void wireProjects();
  void wireAgents();
  void attachAgents(AgentManager& manager);
  void detachAgents();
  void scheduleAgentViews();
  void refreshAgentViews();
  void selectAgent(const QString& agentId);
  void retryTaskFromUi(const QString& taskId);
  void showHandoff(const QString& agentId);
  void updateMascot();
  void refreshProjects();
  void activateProject(std::shared_ptr<ProjectSession> session);
  void showPendingTab();
  void applyProjectSkills();
  void changeProject(const QString& id, std::function<void(core::projects::ProjectInfo&)> change);
  void projectChanged(const core::projects::ProjectInfo& project);
  void scheduleOverview();
  void refreshOverview();
  void refreshArtifacts();
  void loadArtifactVersions(const QString& id);
  void fillProjectSettings();
  void saveProjectSettings(const ui::ProjectSettingsData& data);
  void persistConfig(const char* pointer, const QString& value);
  void saveConfig();
  void wireMcp();
  void refreshMcpServers();
  void refreshMcpLog();
  void setMcpServers(const nlohmann::json& servers);
  void applyProvider();
  void makeUpdater();
  void showUpdate();

  AppContext& context_;
  std::unique_ptr<ui::ThemeManager> theme_;
  std::unique_ptr<ChatController> chat_;
  std::unique_ptr<ProviderService> providers_;
  std::unique_ptr<ui::MainWindow> window_;
  std::unique_ptr<ActivityModel> activity_;
  ui::PermissionPrompter* prompter_ = nullptr;  // owned by the window
  std::shared_ptr<ProjectSession> active_;      // the open project; its storage outlives the chat's use of it
  std::unique_ptr<ActivityModel> projectActivity_;
  QTimer* overviewTimer_ = nullptr;
  int pendingTab_ = 0;                          // tab to show once the opening project is ready
  std::unique_ptr<IHandoffApprover> approver_;  // handoff previews (spec 10.2)
  std::unique_ptr<IUserAsker> asker_;           // user.ask
  QTimer* agentViewsTimer_ = nullptr;           // coalesces agent/task changes into one refresh
  QString selectedAgent_;
  std::unique_ptr<UiWatchdog> watchdog_;  // GUI stalls > 50 ms (spec 12.2.1)
  std::unique_ptr<UpdateManager> updates_;
  bool manualCheck_ = false;  // report "up to date" only when the user asked
  ui::MascotInputs mascot_;   // what the sidebar and status bar mascot show (spec 15.2)
};

}  // namespace od::app
