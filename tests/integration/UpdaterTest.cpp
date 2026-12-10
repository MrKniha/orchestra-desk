// Updater over real HTTP (spec 13.5, 14.5; acceptance 32): signed manifest, bad signature, downgrade,
// package hash check and the atomic AppImage swap.
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>

#include <QCryptographicHash>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include "od/infra/net/HttpClient.hpp"
#include "od/infra/updater/Updater.hpp"

#include "../mock_provider/MockLlmServer.hpp"
#include "UpdateManager.hpp"

using od::app::UpdateManager;
using od::test::MockLlmServer;
namespace up = od::infra::updater;
namespace cu = od::core::update;

namespace {

template <typename Pred>
bool waitFor(Pred pred) {
  return QTest::qWaitFor(pred, 10000);
}

QByteArray manifest(const QByteArray& version) {
  return "{\"schema\":1,\"channel\":\"stable\",\"version\":\"" + version + "\",\"notes\":\"New\",\"packages\":{\"" +
         QByteArray::fromStdString(up::platformKey({})) + "\":{\"url\":\"https://example.org/pkg\",\"sha256\":\"" +
         QByteArray(64, 'c') + "\"}}}";
}

MockLlmServer::Response json(const QByteArray& body) {
  MockLlmServer::Response r;
  r.headers = {{"Content-Type", "application/json"}};
  r.chunks = {body};
  return r;
}

std::string readAll(const std::filesystem::path& p) {
  std::ifstream in(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

}  // namespace

class UpdaterTest : public QObject {
  Q_OBJECT

 private:
  od::infra::net::QtHttpClient http_;
  up::KeyPair keys_ = up::generateKeyPair();
  QTemporaryDir dir_;

  UpdateManager::Settings settings(const MockLlmServer& server, const char* current) {
    UpdateManager::Settings s;
    s.publicKey = keys_.publicKey;
    s.url = QString::fromLatin1(server.baseUrl() + "/update-manifest-stable.json");
    s.current = cu::Version::parse(current).value();
    s.platform = up::platformKey({});
    s.language = "sk";
    s.downloadDir = dir_.path();
    return s;
  }

  // Runs one check against `envelope` and returns (offered, message).
  std::pair<bool, QString> checkWith(const QByteArray& envelope, const char* current) {
    MockLlmServer server;
    server.enqueue(json(envelope));
    UpdateManager m(http_, settings(server, current));
    QSignalSpy spy(&m, &UpdateManager::checkFinished);
    m.check();
    if (!waitFor([&] { return spy.count() == 1; })) {
      return {false, QStringLiteral("timeout")};
    }
    return {spy.at(0).at(0).toBool(), spy.at(0).at(1).toString()};
  }

 private slots:
  void offersANewerSignedVersion() {
    const auto [offered, message] = checkWith(up::makeEnvelope(manifest("9.0.0"), keys_.privateKey), "0.1.0");
    QVERIFY2(offered, qPrintable(message));
    QVERIFY(message.contains(QStringLiteral("9.0.0")));
  }

  void rejectsABadSignature() {
    const auto other = up::generateKeyPair();
    const auto [offered, message] = checkWith(up::makeEnvelope(manifest("9.0.0"), other.privateKey), "0.1.0");
    QVERIFY(!offered);
    QVERIFY2(message.contains(QStringLiteral("signature")), qPrintable(message));
  }

  void rejectsADowngrade() {
    const auto [offered, message] = checkWith(up::makeEnvelope(manifest("0.0.9"), keys_.privateKey), "0.1.0");
    QVERIFY(!offered);
    QVERIFY2(message.contains(QStringLiteral("up to date")), qPrintable(message));
  }

  void refusesPlainHttpToRemoteHosts() {
    UpdateManager::Settings s;
    s.publicKey = keys_.publicKey;
    s.url = QStringLiteral("http://updates.example.org/manifest.json");
    UpdateManager m(http_, s);
    QSignalSpy spy(&m, &UpdateManager::checkFinished);
    m.check();
    QVERIFY(waitFor([&] { return spy.count() == 1; }));
    QVERIFY(!spy.at(0).at(0).toBool());
    QVERIFY(spy.at(0).at(1).toString().contains(QStringLiteral("https")));
  }

  void downloadChecksTheHash() {
    const QByteArray body(100000, 'x');
    for (const bool good : {false, true}) {
      MockLlmServer server;
      auto r = json(body);
      r.headers = {{"Content-Type", "application/octet-stream"}};
      server.enqueue(r);
      cu::Package pkg;
      pkg.url = (server.baseUrl() + "/pkg").toStdString();
      pkg.size = static_cast<std::uint64_t>(body.size());
      pkg.sha256 = good ? QCryptographicHash::hash(body, QCryptographicHash::Sha256).toHex().toStdString()
                        : std::string(64, '0');
      const auto dest = std::filesystem::path(dir_.filePath(QStringLiteral("pkg.bin")).toStdString());
      // The callback runs on the HTTP thread.
      std::mutex mutex;
      std::optional<std::string> result;
      up::DownloadCallbacks cb;
      cb.finished = [&](std::string e) {
        const std::lock_guard lock(mutex);
        result = std::move(e);
      };
      up::downloadPackage(http_, pkg, dest, cb);
      QVERIFY(waitFor([&] {
        const std::lock_guard lock(mutex);
        return result.has_value();
      }));
      const std::string error = [&] {
        const std::lock_guard lock(mutex);
        return *result;
      }();
      if (good) {
        QVERIFY2(error.empty(), error.c_str());
        QCOMPARE(readAll(dest).size(), static_cast<std::size_t>(body.size()));
      } else {
        QVERIFY(error.find("SHA-256") != std::string::npos);
        QVERIFY(!std::filesystem::exists(dest));
        QVERIFY(!std::filesystem::exists(std::filesystem::path(dest).concat(".part")));
      }
    }
  }

  void appImageIsReplacedAtomically() {
    const auto target = std::filesystem::path(dir_.filePath(QStringLiteral("Orchestra.AppImage")).toStdString());
    const auto fresh = std::filesystem::path(dir_.filePath(QStringLiteral("new.AppImage")).toStdString());
    std::ofstream(target) << "old";
    std::ofstream(fresh) << "new";
    up::replaceFileAtomically(fresh, target);
    QCOMPARE(readAll(target), std::string("new"));
    QVERIFY(!std::filesystem::exists(std::filesystem::path(target).concat(".new")));
  }

  void installWaitsForAgents() {
    MockLlmServer server;
    server.enqueue(json(up::makeEnvelope(manifest("9.0.0"), keys_.privateKey)));
    UpdateManager m(http_, settings(server, "0.1.0"));
    QSignalSpy spy(&m, &UpdateManager::checkFinished);
    m.check();
    QVERIFY(waitFor([&] { return spy.count() == 1; }));
    QVERIFY(m.offer().has_value());
    const auto r = m.install(true);
    QVERIFY(!r.ok);
    if (!m.offer()->notifyOnly) {
      QVERIFY2(r.message.contains(QStringLiteral("agents")), qPrintable(r.message));
    }
  }
};

QTEST_GUILESS_MAIN(UpdaterTest)
#include "UpdaterTest.moc"
