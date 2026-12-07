#pragma once

#include <map>
#include <string>
#include <vector>

#include <QObject>
#include <QString>

#include "od/core/providers/Provider.hpp"
#include "od/ui/SettingsDialog.hpp"

namespace od::app {

class AppContext;

// App-side glue for model providers: API keys from the keychain, settings from config.json, and which
// provider/model the chat uses. Lives on the GUI thread.
class ProviderService final : public QObject {
  Q_OBJECT

 public:
  explicit ProviderService(AppContext& context, QObject* parent = nullptr);

  void loadKeys();  // asynchronous; emits changed() as keys arrive

  [[nodiscard]] core::providers::IModelProvider* activeProvider() const;
  [[nodiscard]] std::string activeModel() const;
  [[nodiscard]] QString label() const;  // "Anthropic · claude-opus-5-5"
  [[nodiscard]] std::string systemPrompt() const;
  [[nodiscard]] int maxOutputTokens() const;
  [[nodiscard]] std::size_t contextBudget() const;

  [[nodiscard]] std::vector<ui::ProviderForm> forms() const;
  // Applies an accepted settings dialog: config (saved off the GUI thread), provider settings, keychain.
  void apply(const QString& activeId, const std::vector<ui::ProviderForm>& forms,
             const std::map<QString, QString>& keyChanges, const QString& systemPrompt);
  // Lists models with unsaved dialog values; the provider's saved settings are restored afterwards.
  void listModels(const QString& providerId, const QString& baseUrl, const QString& typedKey, QObject* context,
                  std::function<void(QStringList, QString)> done);

 signals:
  void changed();
  void problem(const QString& message);

 private:
  void setConfig(const std::string& pointer, nlohmann::json value);
  void saveConfig();

  AppContext& context_;
  std::map<std::string, bool> hasKey_;
};

}  // namespace od::app
