#include "od/ui/theme/Theme.hpp"

#include <cmath>

#include <QApplication>
#include <QGuiApplication>
#include <QStyleHints>

namespace od::ui {

DesignTokens tokensFor(bool dark) {
  DesignTokens t;
  t.dark = dark;
  if (dark) {
    t.background = QColor(0x26, 0x26, 0x24);
    t.surface = QColor(0x30, 0x30, 0x2E);
    t.surfaceAlt = QColor(0x1F, 0x1E, 0x1D);
    t.border = QColor(0x45, 0x44, 0x40);
    t.text = QColor(0xEC, 0xEB, 0xE6);
    t.textMuted = QColor(0xA3, 0xA2, 0x9C);
    t.accent = QColor(0xD9, 0x77, 0x57);
    t.onAccent = QColor(0x1F, 0x1E, 0x1D);
    t.link = QColor(0xE0, 0x8A, 0x6C);
    t.danger = QColor(0xEF, 0x53, 0x50);
    t.success = QColor(0x66, 0xBB, 0x6A);
    t.warning = QColor(0xFF, 0xB7, 0x4D);
    t.codeBackground = QColor(0x1A, 0x1A, 0x19);
    t.userBubble = QColor(0x3A, 0x39, 0x36);
  } else {
    t.background = QColor(0xFA, 0xF9, 0xF5);
    t.surface = QColor(0xFF, 0xFF, 0xFF);
    t.surfaceAlt = QColor(0xF0, 0xEE, 0xE6);
    t.border = QColor(0xDE, 0xDC, 0xD1);
    t.text = QColor(0x1F, 0x1E, 0x1D);
    t.textMuted = QColor(0x6B, 0x6A, 0x66);
    t.accent = QColor(0xB4, 0x53, 0x2F);
    t.onAccent = QColor(0xFF, 0xFF, 0xFF);
    t.link = QColor(0xA9, 0x50, 0x2F);
    t.danger = QColor(0xC6, 0x28, 0x28);
    t.success = QColor(0x2E, 0x7D, 0x32);
    t.warning = QColor(0xB2, 0x6A, 0x00);
    t.codeBackground = QColor(0xF3, 0xF1, 0xEA);
    t.userBubble = QColor(0xF0, 0xEE, 0xE6);
  }
  return t;
}

QPalette paletteFor(const DesignTokens& t) {
  QPalette p;
  p.setColor(QPalette::Window, t.background);
  p.setColor(QPalette::WindowText, t.text);
  p.setColor(QPalette::Base, t.surface);
  p.setColor(QPalette::AlternateBase, t.surfaceAlt);
  p.setColor(QPalette::Text, t.text);
  p.setColor(QPalette::PlaceholderText, t.textMuted);
  p.setColor(QPalette::Button, t.surface);
  p.setColor(QPalette::ButtonText, t.text);
  p.setColor(QPalette::Highlight, t.accent);
  p.setColor(QPalette::HighlightedText, t.onAccent);
  p.setColor(QPalette::Link, t.link);
  p.setColor(QPalette::ToolTipBase, t.surface);
  p.setColor(QPalette::ToolTipText, t.text);
  p.setColor(QPalette::Mid, t.border);
  p.setColor(QPalette::Disabled, QPalette::Text, t.textMuted);
  p.setColor(QPalette::Disabled, QPalette::ButtonText, t.textMuted);
  p.setColor(QPalette::Disabled, QPalette::WindowText, t.textMuted);
  return p;
}

QString styleSheetFor(const DesignTokens& t) {
  const auto c = [](const QColor& col) { return col.name(); };
  return QStringLiteral(
             "QWidget#Sidebar { background:%1; }"
             "QPushButton { border:1px solid %2; border-radius:%3px; padding:6px 12px; }"
             "QPushButton:hover { background:%1; }"
             "QPushButton:focus { border:2px solid %4; }"
             "QPushButton#PrimaryButton { background:%4; color:%5; border:none; }"
             "QPushButton#KillSwitch { background:%6; color:white; border:none; font-weight:600; }"
             "QLineEdit, QPlainTextEdit { border:1px solid %2; border-radius:%3px; padding:6px; background:%7; }"
             "QLineEdit:focus, QPlainTextEdit:focus { border:2px solid %4; }"
             "QListView { border:none; background:transparent; }"
             "QTabWidget::pane { border:none; }"
             "QLabel#SectionHeader { color:%8; font-weight:600; padding:8px 4px 2px 4px; }"
             "QToolButton { border:none; border-radius:%9px; padding:4px; }"
             "QToolButton:hover { background:%1; }")
      .arg(c(t.surfaceAlt), c(t.border), QString::number(t.radius), c(t.accent), c(t.onAccent), c(t.danger),
           c(t.surface), c(t.textMuted), QString::number(t.radiusSmall));
}

double contrastRatio(const QColor& a, const QColor& b) {
  const auto lum = [](const QColor& col) {
    const auto ch = [](double v) { return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
    return 0.2126 * ch(col.redF()) + 0.7152 * ch(col.greenF()) + 0.0722 * ch(col.blueF());
  };
  const double la = lum(a);
  const double lb = lum(b);
  return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

ThemeManager::ThemeManager(QObject* parent) : QObject(parent), tokens_(tokensFor(false)) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
  connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, [this] {
    if (mode_ == ThemeMode::System) {
      apply();
    }
  });
#endif
}

bool ThemeManager::systemPrefersDark() const {
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
  return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
#else
  // Qt < 6.5 has no color scheme API: infer from the platform palette.
  return QGuiApplication::palette().color(QPalette::Window).lightness() < 128;
#endif
}

void ThemeManager::setMode(ThemeMode mode) {
  mode_ = mode;
  apply();
}

void ThemeManager::toggle() {
  setMode(tokens_.dark ? ThemeMode::Light : ThemeMode::Dark);
}

void ThemeManager::apply() {
  const bool dark = mode_ == ThemeMode::Dark || (mode_ == ThemeMode::System && systemPrefersDark());
  tokens_ = tokensFor(dark);
  if (auto* app = qobject_cast<QApplication*>(QCoreApplication::instance())) {
    QApplication::setPalette(paletteFor(tokens_));
    app->setStyleSheet(styleSheetFor(tokens_));
  }
  emit themeChanged(dark);
}

ThemeMode ThemeManager::modeFromString(const QString& s) {
  if (s == QLatin1String("light")) {
    return ThemeMode::Light;
  }
  return s == QLatin1String("dark") ? ThemeMode::Dark : ThemeMode::System;
}

QString ThemeManager::toString(ThemeMode m) {
  switch (m) {
    case ThemeMode::Light:
      return QStringLiteral("light");
    case ThemeMode::Dark:
      return QStringLiteral("dark");
    case ThemeMode::System:
      break;
  }
  return QStringLiteral("system");
}

}  // namespace od::ui
