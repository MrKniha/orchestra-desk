#pragma once

#include <optional>
#include <string>

#include <QByteArray>
#include <QObject>
#include <QString>

#include "od/core/update/Update.hpp"

namespace od::infra::net {
class IHttpClient;
}
namespace od::core::config {
class ConfigStore;
}

namespace od::app {

// Spec 14.5: check, download and install updates. GUI thread; the network work runs on the HTTP thread.
class UpdateManager final : public QObject {
  Q_OBJECT

 public:
  struct Settings {
    QByteArray publicKey;  // raw 32 bytes; empty = updates are off
    QString url;           // manifest URL, {channel} already replaced
    core::update::Channel channel = core::update::Channel::Stable;
    core::update::Version current;
    std::string platform;  // Manifest::packages key, "" = no package for this platform
    std::string language;  // for release notes
    QByteArray appImage;   // $APPIMAGE when running from one
    QString downloadDir;
  };
  // Build key and URL, overridden by /updates in the config.
  [[nodiscard]] static Settings fromConfig(const core::config::ConfigStore& config, const QString& downloadDir);

  UpdateManager(infra::net::IHttpClient& http, Settings settings, QObject* parent = nullptr);

  [[nodiscard]] bool configured() const { return settings_.publicKey.size() == 32 && !settings_.url.isEmpty(); }
  [[nodiscard]] const Settings& settings() const { return settings_; }
  [[nodiscard]] const std::optional<core::update::Offer>& offer() const { return offer_; }
  [[nodiscard]] const QString& downloadedFile() const { return downloaded_; }

  void check();
  void download();  // the current offer

  struct InstallResult {
    bool ok = false;
    bool quitNow = false;        // the installer runs after the app exits (Windows)
    bool restartNeeded = false;  // AppImage replaced
    QString message;
  };
  // Spec 14.5: never while agents run. `agentsRunning` comes from the agent managers.
  InstallResult install(bool agentsRunning);

 signals:
  void checkFinished(bool offered, const QString& message);
  void downloadProgress(qint64 received, qint64 total);
  void downloadFinished(const QString& error);

 private:
  infra::net::IHttpClient& http_;
  Settings settings_;
  std::optional<core::update::Offer> offer_;
  QString downloaded_;
  bool busy_ = false;
};

}  // namespace od::app
