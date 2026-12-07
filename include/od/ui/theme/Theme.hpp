#pragma once

#include <QColor>
#include <QObject>
#include <QPalette>
#include <QString>

namespace od::ui {

// One set of design tokens drives both QPalette and QSS (spec 5.12).
struct DesignTokens {
  bool dark = false;
  QColor background;  // window
  QColor surface;     // panels, cards
  QColor surfaceAlt;  // hover, sidebar
  QColor border;
  QColor text;
  QColor textMuted;
  QColor accent;    // terracotta
  QColor onAccent;  // text on accent
  QColor link;
  QColor danger;
  QColor success;
  QColor warning;
  QColor codeBackground;
  QColor userBubble;
  int radius = 10;
  int radiusSmall = 8;
  int spacing = 8;
};

[[nodiscard]] DesignTokens tokensFor(bool dark);
[[nodiscard]] QPalette paletteFor(const DesignTokens& t);
[[nodiscard]] QString styleSheetFor(const DesignTokens& t);
// WCAG 2.x contrast ratio (1..21).
[[nodiscard]] double contrastRatio(const QColor& a, const QColor& b);

enum class ThemeMode { System, Light, Dark };

// Applies palette + QSS to the application and follows the system scheme in System mode.
class ThemeManager final : public QObject {
  Q_OBJECT

 public:
  explicit ThemeManager(QObject* parent = nullptr);

  void setMode(ThemeMode mode);
  [[nodiscard]] ThemeMode mode() const noexcept { return mode_; }
  [[nodiscard]] const DesignTokens& tokens() const noexcept { return tokens_; }
  [[nodiscard]] bool isDark() const noexcept { return tokens_.dark; }
  void toggle();  // light <-> dark (leaves System mode)

  [[nodiscard]] static ThemeMode modeFromString(const QString& s);
  [[nodiscard]] static QString toString(ThemeMode m);

 signals:
  void themeChanged(bool dark);

 private:
  void apply();
  [[nodiscard]] bool systemPrefersDark() const;

  ThemeMode mode_ = ThemeMode::System;
  DesignTokens tokens_;
};

}  // namespace od::ui
