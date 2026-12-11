#pragma once

#include <QString>

class QCoreApplication;

namespace od::app {

// Spec 5.12: installs the app's and Qt's own translations for "sk" or "en". English is the source language,
// so "en" only adds plural forms. Returns false when the app translation is missing.
bool installTranslations(QCoreApplication& app, const QString& language);

}  // namespace od::app
