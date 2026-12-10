#include "Translations.hpp"

#include <QCoreApplication>
#include <QLibraryInfo>
#include <QLocale>
#include <QTranslator>

namespace od::app {

bool installTranslations(QCoreApplication& app, const QString& language) {
  const QString lang = language == QLatin1String("en") ? QStringLiteral("en") : QStringLiteral("sk");
  QLocale::setDefault(QLocale(lang));
  // Qt's own strings (standard buttons, file dialogs). Missing in some installs: not an error.
  auto* qt = new QTranslator(&app);
  if (qt->load(QLocale(lang), QStringLiteral("qtbase"), QStringLiteral("_"),
               QLibraryInfo::path(QLibraryInfo::TranslationsPath))) {
    QCoreApplication::installTranslator(qt);
  } else {
    delete qt;
  }
  auto* own = new QTranslator(&app);
  if (!own->load(QStringLiteral(":/i18n/orchestra-desk_%1.qm").arg(lang))) {
    delete own;
    return false;
  }
  QCoreApplication::installTranslator(own);
  return true;
}

}  // namespace od::app
