#pragma once

#include <map>
#include <vector>

#include <QDialog>
#include <QString>
#include <QStringList>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;

namespace od::ui {

// One model provider as the settings dialog shows it. The dialog never sees a stored API key, only whether one exists.
struct ProviderForm {
  QString id;
  QString name;
  QString baseUrl;
  QString model;
  bool usesEndpoint = true;  // false for the offline mock provider
  bool hasKey = false;
};

// General, update and appearance choices (spec 5.11). Values are the config strings ("sk", "dark", "beta").
struct GeneralForm {
  QString language = QStringLiteral("sk");
  QString theme = QStringLiteral("system");
  QString updateChannel = QStringLiteral("stable");
  bool autoCheckUpdates = true;
  bool updatesConfigured = false;  // false: this build has no update key, the check button stays off
};

// Settings (spec 5.11), M3 scope: model providers and the system prompt. Edits apply only on OK.
class SettingsDialog final : public QDialog {
  Q_OBJECT

 public:
  SettingsDialog(std::vector<ProviderForm> providers, const QString& activeId, const QString& systemPrompt,
                 QWidget* parent = nullptr);

  [[nodiscard]] QString activeProvider() const;
  [[nodiscard]] std::vector<ProviderForm> providers() const;
  // Keys typed in this session (provider id -> key); an empty value means "forget the stored key".
  [[nodiscard]] const std::map<QString, QString>& keyChanges() const noexcept { return keyChanges_; }
  [[nodiscard]] QString systemPrompt() const;
  void setGeneral(const GeneralForm& form);
  [[nodiscard]] GeneralForm general() const;

  [[nodiscard]] static bool isSafeEndpoint(const QString& url);  // https, or http to this computer

 signals:
  // "Load models" pressed: the receiver lists models with these (unsaved) values and calls setModels().
  void modelsRequested(const QString& providerId, const QString& baseUrl, const QString& typedKey);
  void checkForUpdatesRequested();

 public slots:
  void setModels(const QString& providerId, const QStringList& models, const QString& error);
  void setUpdateStatus(const QString& text);

 private:
  struct Page {
    ProviderForm form;
    QLineEdit* baseUrl = nullptr;
    QComboBox* model = nullptr;
    QLineEdit* key = nullptr;
    QPushButton* load = nullptr;
    QPushButton* forget = nullptr;
    QLabel* status = nullptr;
  };

  void validate();

  std::vector<Page> pages_;
  QComboBox* active_;
  QStackedWidget* stack_;
  QPlainTextEdit* systemPrompt_;
  QPushButton* ok_ = nullptr;
  QComboBox* language_ = nullptr;
  QComboBox* theme_ = nullptr;
  QComboBox* channel_ = nullptr;
  QCheckBox* autoCheck_ = nullptr;
  QPushButton* checkNow_ = nullptr;
  QLabel* updateStatus_ = nullptr;
  bool updatesConfigured_ = false;
  std::map<QString, QString> keyChanges_;
};

}  // namespace od::ui
