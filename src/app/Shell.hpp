#pragma once

#include <memory>

#include <nlohmann/json_fwd.hpp>

#include <QObject>

namespace od::ui {
class MainWindow;
class PermissionPrompter;
class ThemeManager;
}  // namespace od::ui

namespace od::app {

class ActivityModel;
class AppContext;
class ChatController;
class ProviderService;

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
  void openSettings();
  void openSkills();

  void show();

 private:
  void persistConfig(const char* pointer, const QString& value);
  void saveConfig();
  void wireMcp();
  void refreshMcpServers();
  void refreshMcpLog();
  void setMcpServers(const nlohmann::json& servers);
  void applyProvider();

  AppContext& context_;
  std::unique_ptr<ui::ThemeManager> theme_;
  std::unique_ptr<ChatController> chat_;
  std::unique_ptr<ProviderService> providers_;
  std::unique_ptr<ui::MainWindow> window_;
  std::unique_ptr<ActivityModel> activity_;
  ui::PermissionPrompter* prompter_ = nullptr;  // owned by the window
};

}  // namespace od::app
