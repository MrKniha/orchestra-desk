#include "UpdateManager.hpp"

#include <filesystem>

#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QUrl>

#include "od/core/BuildInfo.hpp"
#include "od/core/config/ConfigStore.hpp"
#include "od/core/util/Inbox.hpp"
#include "od/infra/updater/Updater.hpp"

namespace od::app {

namespace {

QString qs(std::string_view s) {
  return QString::fromUtf8(s.data(), static_cast<qsizetype>(s.size()));
}

}  // namespace

UpdateManager::Settings UpdateManager::fromConfig(const core::config::ConfigStore& config, const QString& downloadDir) {
  Settings s;
  const auto key = QByteArray::fromBase64Encoding(
      QByteArray(core::build::kUpdatePublicKey.data(), static_cast<qsizetype>(core::build::kUpdatePublicKey.size())),
      QByteArray::AbortOnBase64DecodingErrors);
  if (key && key.decoded.size() == 32) {
    s.publicKey = key.decoded;
  }
  s.channel = core::update::channelFromString(config.get<std::string>("/updates/channel"))
                  .value_or(core::update::Channel::Stable);
  QString url = QString::fromStdString(config.get<std::string>("/updates/url"));
  if (url.isEmpty()) {
    url = qs(core::build::kUpdateUrl);
  }
  s.url = url.replace(QStringLiteral("{channel}"), qs(core::update::toString(s.channel)));
  s.current = core::update::Version::parse(core::build::kVersion).value_or(core::update::Version{});
  s.appImage = qgetenv("APPIMAGE");
  s.platform = infra::updater::platformKey(s.appImage);
  s.language = config.get<std::string>("/general/language");
  s.downloadDir = downloadDir;
  return s;
}

UpdateManager::UpdateManager(infra::net::IHttpClient& http, Settings settings, QObject* parent)
    : QObject(parent), http_(http), settings_(std::move(settings)) {}

void UpdateManager::check() {
  if (!configured()) {
    emit checkFinished(false, tr("Updates are not configured for this build."));
    return;
  }
  if (busy_) {
    return;
  }
  busy_ = true;
  infra::updater::fetchManifest(
      http_, QUrl(settings_.url), settings_.publicKey,
      [this, inbox = core::util::Inbox::of(this)](std::optional<core::update::Manifest> m, std::string error) {
        inbox.post([this, m = std::move(m), error = std::move(error)] {
          busy_ = false;
          if (!m) {
            emit checkFinished(false, tr("Update check failed: %1").arg(QString::fromStdString(error)));
            return;
          }
          const auto d =
              core::update::decide(*m, settings_.current, settings_.channel, settings_.platform, settings_.language);
          switch (d.verdict) {
            case core::update::Verdict::Offer:
              offer_ = d.offer;
              downloaded_.clear();
              emit checkFinished(
                  true, tr("Version %1 is available.").arg(QString::fromStdString(offer_->version.toString())));
              return;
            case core::update::Verdict::NoPackage:
              emit checkFinished(false, tr("A newer version exists, but not for this platform."));
              return;
            case core::update::Verdict::WrongChannel:
            case core::update::Verdict::UpToDate:
              emit checkFinished(false, tr("Orchestra Desk is up to date."));
              return;
          }
        });
      });
}

void UpdateManager::download() {
  if (!offer_ || offer_->notifyOnly || busy_) {
    return;
  }
  busy_ = true;
  QString name = QFileInfo(QUrl(QString::fromStdString(offer_->package.url)).path()).fileName();
  if (name.isEmpty() || name.startsWith(QLatin1Char('.'))) {
    name = QStringLiteral("orchestra-desk-update");
  }
  const QString dest = QDir(settings_.downloadDir).filePath(name);
  infra::updater::DownloadCallbacks cb;
  const auto inbox = core::util::Inbox::of(this);
  cb.progress = [this, inbox](std::uint64_t received, std::uint64_t total) {
    inbox.post(
        [this, received, total] { emit downloadProgress(static_cast<qint64>(received), static_cast<qint64>(total)); });
  };
  cb.finished = [this, inbox, dest](std::string error) {
    inbox.post([this, dest, error = std::move(error)] {
      busy_ = false;
      if (error.empty()) {
        downloaded_ = dest;
      }
      emit downloadFinished(QString::fromStdString(error));
    });
  };
  infra::updater::downloadPackage(http_, offer_->package, std::filesystem::path(dest.toStdString()), std::move(cb));
}

UpdateManager::InstallResult UpdateManager::install(bool agentsRunning) {
  InstallResult r;
  if (!offer_) {
    r.message = tr("There is no update to install.");
    return r;
  }
  if (offer_->notifyOnly) {
    r.message = tr("Install the update with your system package manager.");
    return r;
  }
  if (agentsRunning) {
    r.message = tr("Stop the running agents before installing the update.");
    return r;
  }
  if (downloaded_.isEmpty()) {
    r.message = tr("Download the update first.");
    return r;
  }
  if (settings_.platform == core::update::kLinuxAppImage) {
    try {
      infra::updater::replaceFileAtomically(downloaded_.toStdString(), settings_.appImage.toStdString());
    } catch (const std::exception& e) {
      r.message = tr("The update could not replace the AppImage: %1").arg(QString::fromUtf8(e.what()));
      return r;
    }
    r.ok = true;
    r.restartNeeded = true;
    r.message = tr("Update installed. Restart Orchestra Desk to use it.");
    return r;
  }
#if defined(Q_OS_WIN)
  r.ok = QProcess::startDetached(downloaded_, {});
  r.quitNow = r.ok;
  r.message = r.ok ? tr("The installer is starting.") : tr("The installer could not be started.");
#else
  r.ok = QDesktopServices::openUrl(QUrl::fromLocalFile(downloaded_));
  r.message =
      r.ok ? tr("Drag Orchestra Desk to Applications to finish the update.") : tr("The update could not be opened.");
#endif
  return r;
}

}  // namespace od::app
