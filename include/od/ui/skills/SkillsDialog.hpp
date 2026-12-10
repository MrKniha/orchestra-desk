#pragma once

#include <QDialog>
#include <QStringList>

class QLabel;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QTableWidget;
class QTabWidget;
class QTextBrowser;
class QComboBox;

namespace od::ui {

// What the preview shows before a skill is installed (spec 7.2 step 3). Plain data: the app layer fills it.
struct SkillPreview {
  QString name;
  QString version;
  QString description;
  QString author;
  QString license;
  QString skillMd;                       // raw text of SKILL.md
  QList<QPair<QString, QString>> files;  // path, SHA-256
  QStringList permissions;
  QStringList runtimes;
  QStringList requires_;
  QString origin;  // "ZIP: /path", "git: url @ commit", "folder: /path"
  bool foreign = true;
  QStringList errors;
  QStringList warnings;
  QStringList conflicts;
};

// Metadata, rendered and raw SKILL.md, files with hashes, permissions, runtimes, origin; a strong warning for
// third-party skills. Install is never the default button.
class SkillPreviewDialog final : public QDialog {
  Q_OBJECT

 public:
  explicit SkillPreviewDialog(const SkillPreview& preview, QWidget* parent = nullptr);
  [[nodiscard]] QPushButton* installButton() const noexcept { return install_; }
  [[nodiscard]] QLabel* warning() const noexcept { return warning_; }
  [[nodiscard]] QTableWidget* files() const noexcept { return files_; }
  [[nodiscard]] QPlainTextEdit* raw() const noexcept { return raw_; }
  [[nodiscard]] QLabel* problems() const noexcept { return problems_; }

 private:
  QPushButton* install_ = nullptr;
  QLabel* warning_ = nullptr;
  QLabel* problems_ = nullptr;
  QTableWidget* files_ = nullptr;
  QPlainTextEdit* raw_ = nullptr;
};

struct SkillRow {
  QString name;
  QString description;
  QString activeVersion;
  QStringList versions;
  bool enabled = false;
  bool foreign = false;
  bool changed = false;
  QString origin;
  QString problem;  // dependency problem, if any
};

// The skills library: list, enable/disable, version switch (rollback), remove, approve outside changes, imports.
class SkillsDialog final : public QDialog {
  Q_OBJECT

 public:
  explicit SkillsDialog(QWidget* parent = nullptr);
  void setSkills(const QList<SkillRow>& rows);
  void setBusy(const QString& message);  // empty = idle
  [[nodiscard]] QTableWidget* table() const noexcept { return table_; }
  [[nodiscard]] QString selected() const;

 signals:
  void importFolderRequested(const QString& folder);
  void importZipRequested(const QString& file);
  void importGitRequested(const QString& url, const QString& ref);
  void enabledChanged(const QString& name, bool enabled);
  void versionChosen(const QString& name, const QString& version);
  void removeRequested(const QString& name);
  void approveRequested(const QString& name);

 private:
  void selectionChanged();

  QTableWidget* table_ = nullptr;
  QLabel* status_ = nullptr;
  QPushButton* toggle_ = nullptr;
  QComboBox* version_ = nullptr;
  QPushButton* remove_ = nullptr;
  QPushButton* approve_ = nullptr;
  QList<SkillRow> rows_;
};

}  // namespace od::ui
