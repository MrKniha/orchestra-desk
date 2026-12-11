// M11 UI: translations, first-run onboarding, settings for language/updates, the update dialog, safe mode.
#include <filesystem>
#include <fstream>

#include <nlohmann/json.hpp>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTest>
#include <QTranslator>

#include "od/ui/AboutDialog.hpp"
#include "od/ui/MainWindow.hpp"
#include "od/ui/SettingsDialog.hpp"

#include "AppContext.hpp"
#include "Shell.hpp"
#include "Translations.hpp"
#include "UpdateManager.hpp"

namespace {

template <typename Pred>
bool waitFor(Pred pred) {
  return QTest::qWaitFor(pred, 5000);
}

template <typename T>
T* openDialog() {
  for (auto* w : QApplication::topLevelWidgets()) {
    if (auto* d = qobject_cast<T*>(w); d != nullptr && d->isVisible()) {
      return d;
    }
  }
  return nullptr;
}

std::vector<od::ui::ProviderForm> forms() {
  od::ui::ProviderForm mock;
  mock.id = QStringLiteral("mock");
  mock.name = QStringLiteral("Mock");
  mock.usesEndpoint = false;
  od::ui::ProviderForm anthropic;
  anthropic.id = QStringLiteral("anthropic");
  anthropic.name = QStringLiteral("Anthropic");
  anthropic.baseUrl = QStringLiteral("https://api.anthropic.com");
  return {mock, anthropic};
}

}  // namespace

class ReleaseTest : public QObject {
  Q_OBJECT

 private:
  std::filesystem::path base_;

  std::unique_ptr<od::app::AppContext> context(bool interactive, bool safeMode = false) {
    od::app::AppOptions opt;
    opt.dataDir = base_ / "data";
    opt.configDir = base_ / "config";
    opt.consoleLog = false;
    opt.useOsKeychain = false;
    opt.env = {};
    opt.interactive = interactive;
    opt.safeMode = safeMode;
    return std::make_unique<od::app::AppContext>(opt);
  }

 private slots:
  void init() {
    base_ = std::filesystem::temp_directory_path() / "od_release_ui";
    std::filesystem::remove_all(base_);
  }

  void cleanup() {
    for (auto* t : QApplication::topLevelWidgets()) {
      if (qobject_cast<QDialog*>(t) != nullptr) {
        t->close();
      }
    }
    std::filesystem::remove_all(base_);
  }

  void slovakAndEnglishTranslationsLoad() {
    QVERIFY(od::app::installTranslations(*qApp, QStringLiteral("sk")));
    QCOMPARE(QCoreApplication::translate("od::ui::MainWindow", "Settings"), QStringLiteral("Nastavenia"));
    QCOMPARE(QCoreApplication::translate("od::ui::MainWindow", "%n waiting for approval", nullptr, 3),
             QStringLiteral("3 čakajú na schválenie"));
    QCOMPARE(QCoreApplication::translate("od::ui::MainWindow", "%n waiting for approval", nullptr, 5),
             QStringLiteral("5 čaká na schválenie"));
    od::ui::SettingsDialog d(forms(), QStringLiteral("mock"), {});
    QCOMPARE(d.windowTitle(), QStringLiteral("Nastavenia"));
    // Back to English for the other tests: remove every installed translator.
    for (auto* t : qApp->findChildren<QTranslator*>()) {
      QCoreApplication::removeTranslator(t);
      delete t;
    }
    QVERIFY(od::app::installTranslations(*qApp, QStringLiteral("en")));
    QCOMPARE(QCoreApplication::translate("od::ui::SettingsDialog", "%n model(s) available.", nullptr, 1),
             QStringLiteral("1 model available."));
    for (auto* t : qApp->findChildren<QTranslator*>()) {
      QCoreApplication::removeTranslator(t);
      delete t;
    }
  }

  void onboardingWalksThroughAndReturnsChoices() {
    od::ui::GeneralForm g;
    od::ui::OnboardingDialog d(forms(), g);
    QCOMPARE(d.page(), 0);
    auto* key = d.findChild<QLineEdit*>();
    QVERIFY(key != nullptr);
    QVERIFY(!key->isEnabled());  // the mock provider needs no key
    auto select = [&d](const char* name, const char* value) {
      auto* box = d.findChild<QComboBox*>(QLatin1String(name));
      QVERIFY(box != nullptr);
      box->setCurrentIndex(box->findData(QLatin1String(value)));
    };
    select("OnboardingLanguage", "en");
    select("OnboardingTheme", "dark");
    select("OnboardingProvider", "anthropic");
    QVERIFY(key->isEnabled());
    key->setText(QStringLiteral("sk-test"));
    QSignalSpy accepted(&d, &QDialog::accepted);
    for (int i = 0; i < d.pageCount(); ++i) {
      d.next();
    }
    QCOMPARE(accepted.count(), 1);
    const auto r = d.result();
    QCOMPARE(r.language, QStringLiteral("en"));
    QCOMPARE(r.theme, QStringLiteral("dark"));
    QCOMPARE(r.providerId, QStringLiteral("anthropic"));
    QCOMPARE(r.apiKey, QStringLiteral("sk-test"));
  }

  void firstRunShowsOnboardingOnce() {
    {
      auto ctx = context(true);
      od::app::Shell shell(*ctx);
      shell.show();
      auto* dialog = openDialog<od::ui::OnboardingDialog>();
      QVERIFY(dialog != nullptr);
      auto* language = dialog->findChild<QComboBox*>(QStringLiteral("OnboardingLanguage"));
      language->setCurrentIndex(language->findData(QStringLiteral("en")));
      for (int i = 0; i < dialog->pageCount(); ++i) {
        dialog->next();
      }
      QVERIFY(ctx->config().get<bool>("/general/onboarded"));
      QCOMPARE(ctx->config().get<std::string>("/general/language"), std::string("en"));
      // The save runs on a pool thread: wait until the file on disk holds the new state.
      QVERIFY(waitFor([&] {
        std::ifstream in(base_ / "config" / "config.json");
        const auto saved = nlohmann::json::parse(in, nullptr, false);
        return saved.is_object() && saved.contains("general") && saved["general"].is_object() &&
               saved["general"].value("onboarded", false);
      }));
    }
    auto ctx = context(true);
    QVERIFY(ctx->config().get<bool>("/general/onboarded"));
    od::app::Shell shell(*ctx);
    shell.show();
    QVERIFY(openDialog<od::ui::OnboardingDialog>() == nullptr);
  }

  void testsAndToolsDoNotSeeOnboarding() {
    auto ctx = context(false);
    od::app::Shell shell(*ctx);
    shell.show();
    QVERIFY(openDialog<od::ui::OnboardingDialog>() == nullptr);
  }

  void settingsRoundTripGeneralAndUpdates() {
    od::ui::SettingsDialog d(forms(), QStringLiteral("mock"), {});
    od::ui::GeneralForm g;
    g.language = QStringLiteral("en");
    g.theme = QStringLiteral("light");
    g.updateChannel = QStringLiteral("beta");
    g.autoCheckUpdates = false;
    g.updatesConfigured = false;
    d.setGeneral(g);
    const auto back = d.general();
    QCOMPARE(back.language, g.language);
    QCOMPARE(back.theme, g.theme);
    QCOMPARE(back.updateChannel, g.updateChannel);
    QCOMPARE(back.autoCheckUpdates, false);
    auto* status = d.findChild<QLabel*>(QStringLiteral("UpdateStatus"));
    QVERIFY(status != nullptr);
    QVERIFY(status->text().contains(QStringLiteral("no update key")));
    QPushButton* check = nullptr;
    for (auto* b : d.findChildren<QPushButton*>()) {
      if (b->text() == QStringLiteral("Check now")) {
        check = b;
      }
    }
    QVERIFY(check != nullptr);
    QVERIFY(!check->isEnabled());
    QVERIFY(d.findChild<od::ui::AboutWidget*>() != nullptr);
    QVERIFY(od::ui::AboutWidget::versionText().contains(QStringLiteral("Qt ")));
  }

  void shellAppliesSettingsAndReportsUnconfiguredUpdates() {
    auto ctx = context(false);
    od::app::Shell shell(*ctx);
    shell.show();
    QVERIFY(!shell.updates().configured());  // test builds carry no update key
    QSignalSpy spy(&shell.updates(), &od::app::UpdateManager::checkFinished);
    shell.checkForUpdates();
    QCOMPARE(spy.count(), 1);
    shell.openSettings();
    auto* d = openDialog<od::ui::SettingsDialog>();
    QVERIFY(d != nullptr);
    auto g = d->general();
    g.updateChannel = QStringLiteral("beta");
    g.language = QStringLiteral("en");
    d->setGeneral(g);
    d->accept();
    QCOMPARE(ctx->config().get<std::string>("/updates/channel"), std::string("beta"));
    QCOMPARE(ctx->config().get<std::string>("/general/language"), std::string("en"));
    QVERIFY(shell.updates().settings().channel == od::core::update::Channel::Beta);
    QTest::qWait(200);  // the save runs on a pool thread
  }

  void updateDialogFlow() {
    od::ui::UpdateDialog d(QStringLiteral("9.0.0"), QStringLiteral("<b>notes</b>"), true, false);
    QSignalSpy download(&d, &od::ui::UpdateDialog::downloadRequested);
    QSignalSpy install(&d, &od::ui::UpdateDialog::installRequested);
    QPushButton* dl = nullptr;
    QPushButton* in = nullptr;
    for (auto* b : d.findChildren<QPushButton*>()) {
      if (b->text() == QStringLiteral("Download")) dl = b;
      if (b->text() == QStringLiteral("Install")) in = b;
    }
    QVERIFY(dl && in);
    QVERIFY(!in->isEnabled());
    dl->click();
    QCOMPARE(download.count(), 1);
    d.setDownloaded(QStringLiteral("hash mismatch"));
    QVERIFY(!in->isEnabled());
    QVERIFY(dl->isEnabled());
    d.setDownloaded({});
    QVERIFY(in->isEnabled());
    in->click();
    QCOMPARE(install.count(), 1);

    od::ui::UpdateDialog deb(QStringLiteral("9.0.0"), {}, false, true);
    for (auto* b : deb.findChildren<QPushButton*>()) {
      QVERIFY(b->text() != QStringLiteral("Download") || !b->isVisibleTo(&deb));
    }
  }

  void safeModeIsVisible() {
    auto ctx = context(false, true);
    od::app::Shell shell(*ctx);
    shell.show();
    QVERIFY(shell.window().windowTitle().contains(QStringLiteral("safe mode")));
  }
};

QTEST_MAIN(ReleaseTest)
#include "ReleaseTest.moc"
