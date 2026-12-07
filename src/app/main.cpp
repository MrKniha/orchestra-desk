#include <QApplication>
#include <QCommandLineParser>

#include "od/core/BuildInfo.hpp"
#include "od/ui/MainWindow.hpp"

#include "AppContext.hpp"

int main(int argc, char* argv[]) {
  QApplication app(argc, argv);
  QApplication::setApplicationName(
      QString::fromUtf8(od::core::build::kAppId.data(), static_cast<qsizetype>(od::core::build::kAppId.size())));
  QApplication::setApplicationDisplayName(
      QString::fromUtf8(od::core::build::kAppName.data(), static_cast<qsizetype>(od::core::build::kAppName.size())));
  QApplication::setApplicationVersion(
      QString::fromUtf8(od::core::build::kVersion.data(), static_cast<qsizetype>(od::core::build::kVersion.size())));

  QCommandLineParser parser;
  parser.addHelpOption();
  parser.addVersionOption();
  const QCommandLineOption safeMode(QStringLiteral("safe-mode"),
                                    QStringLiteral("Start without MCP servers and skills."));
  const QCommandLineOption logLevel(QStringLiteral("log-level"), QStringLiteral("trace|debug|info|warn|error."),
                                    QStringLiteral("level"));
  const QCommandLineOption profile(QStringLiteral("profile"), QStringLiteral("Data profile name."),
                                   QStringLiteral("name"), QStringLiteral("default"));
  parser.addOptions({safeMode, logLevel, profile});
  parser.process(app);

  od::app::AppOptions options;
  options.safeMode = parser.isSet(safeMode);
  if (parser.isSet(logLevel)) {
    options.logLevel = parser.value(logLevel).toStdString();
  }
  options.profile = parser.value(profile).toStdString();
  od::app::AppContext context(std::move(options));

  od::ui::MainWindow window;
  QObject::connect(&window, &od::ui::MainWindow::killSwitchRequested, &app,
                   [&context] { context.logger()->warn("kill switch pressed (no agents yet, M4)"); });
  window.show();
  return QApplication::exec();
}
