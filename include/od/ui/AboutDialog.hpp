#pragma once

#include <vector>

#include <QDialog>
#include <QString>
#include <QWidget>

#include "od/ui/SettingsDialog.hpp"

class QComboBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QStackedWidget;
class QTextBrowser;

namespace od::ui {

// "About" (spec 5.11, 14.7, 15.3.6): mascot, version, git hash, Qt version.
class AboutWidget final : public QWidget {
  Q_OBJECT

 public:
  explicit AboutWidget(QWidget* parent = nullptr);
  [[nodiscard]] static QString versionText();  // "0.1.0 (abc123def456), Qt 6.8.1"
};

// First-run onboarding (spec 5.11, 15.3.6): language, theme, a model provider, and the safety basics.
class OnboardingDialog final : public QDialog {
  Q_OBJECT

 public:
  struct Result {
    QString language;
    QString theme;
    QString providerId;
    QString apiKey;  // empty = keep or none (handed straight to the keychain, never stored here)
  };

  OnboardingDialog(std::vector<ProviderForm> providers, const GeneralForm& general, QWidget* parent = nullptr);

  [[nodiscard]] Result result() const;
  [[nodiscard]] int page() const;
  [[nodiscard]] int pageCount() const;
  void next();
  void back();

 private:
  void updateButtons();

  std::vector<ProviderForm> providers_;
  QStackedWidget* pages_;
  QComboBox* language_;
  QComboBox* theme_;
  QComboBox* provider_;
  QLineEdit* key_;
  QLabel* keyNote_;
  QPushButton* back_;
  QPushButton* next_;
};

// Spec 14.5: an available update, its download and install.
class UpdateDialog final : public QDialog {
  Q_OBJECT

 public:
  UpdateDialog(const QString& version, const QString& notes, bool required, bool notifyOnly, QWidget* parent = nullptr);

  void setProgress(qint64 received, qint64 total);
  void setDownloaded(const QString& error);  // empty = ready to install
  void setStatus(const QString& text);

 signals:
  void downloadRequested();
  void installRequested();

 private:
  QLabel* status_;
  QProgressBar* progress_;
  QPushButton* download_;
  QPushButton* install_;
};

}  // namespace od::ui
