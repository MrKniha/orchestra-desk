#pragma once

#include <vector>

#include <QDialog>
#include <QString>
#include <QStringList>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QTextBrowser;

namespace od::ui {

// Wizard for a new project (spec 9.1): name, folder, permission template.
class NewProjectDialog final : public QDialog {
  Q_OBJECT

 public:
  // defaultRoot: where the folder goes when the user does not pick one.
  explicit NewProjectDialog(const QString& defaultRoot, QWidget* parent = nullptr);

  [[nodiscard]] QString name() const;
  [[nodiscard]] QString description() const;
  [[nodiscard]] QString folder() const;              // empty = <defaultRoot>/<name>
  [[nodiscard]] QString permissionTemplate() const;  // standard | read-only | ask-all
  [[nodiscard]] QLineEdit* nameField() const noexcept { return name_; }
  [[nodiscard]] QPushButton* createButton() const noexcept { return create_; }

 private:
  QLineEdit* name_;
  QLineEdit* description_;
  QLineEdit* folder_;
  QComboBox* template_;
  QPushButton* create_;
};

// The cards of the project overview (spec 5.8).
struct ProjectOverviewData {
  QString name;
  QString description;
  int activeAgents = 0;
  int runningTasks = 0;
  QStringList pendingPermissions;  // the shown request first
  QStringList errors;              // newest first
  QStringList artifacts;           // "name · vN", newest first
  qint64 tokens = 0;
  int toolCalls = 0;
  qint64 runtimeSec = 0;
  int maxAgents = 0;
  qint64 maxTokensPerAgent = 0;
  int maxParallelTasks = 0;
  QStringList mcpServers;
  QStringList skills;
  QStringList agents;            // "name – state – task", one per agent (M8)
  bool schedulerHalted = false;  // the project's kill switch stopped it
};

class ProjectOverviewPage final : public QWidget {
  Q_OBJECT

 public:
  explicit ProjectOverviewPage(QWidget* parent = nullptr);
  void setData(const ProjectOverviewData& data);

  [[nodiscard]] QLabel* card(const QString& objectName) const;
  [[nodiscard]] QPushButton* approveButton() const noexcept { return approve_; }
  [[nodiscard]] QPushButton* denyButton() const noexcept { return deny_; }
  [[nodiscard]] QPushButton* killButton() const noexcept { return kill_; }
  [[nodiscard]] QPushButton* resumeButton() const noexcept { return resume_; }

 signals:
  void approveRequested();  // the request shown first, once
  void denyRequested();
  void killRequested();    // spec 11.5: stop every agent of this project
  void resumeRequested();  // let the scheduler start tasks again after a kill
  void artifactsRequested();
  void timelineRequested();

 private:
  QLabel* title_;
  QLabel* agents_;
  QLabel* tasks_;
  QLabel* pending_;
  QLabel* errors_;
  QLabel* artifacts_;
  QLabel* usage_;
  QLabel* connections_;
  QPushButton* approve_;
  QPushButton* deny_;
  QPushButton* kill_;
  QPushButton* resume_;
};

// Versioned artifacts (spec 9.2): list, versions with provenance, content, diff and restore.
struct ArtifactRow {
  QString id;
  QString name;
  int currentVersion = 0;
};
struct ArtifactVersionRow {
  int version = 0;
  QString author;
  QString created;  // already formatted
  QString note;
  QString sha256;
  QStringList provenance;  // "kind: ref"
  int parentVersion = 0;   // 0 = none
};

class ArtifactsPage final : public QWidget {
  Q_OBJECT

 public:
  explicit ArtifactsPage(QWidget* parent = nullptr);
  void setArtifacts(const std::vector<ArtifactRow>& rows);
  void setVersions(const QString& artifactId, const std::vector<ArtifactVersionRow>& rows);
  void setContent(const QString& artifactId, int version, const QString& text);
  void setDiff(const QString& text);
  void showError(const QString& text);

  [[nodiscard]] QListWidget* artifactList() const noexcept { return artifacts_; }
  [[nodiscard]] QListWidget* versionList() const noexcept { return versions_; }
  [[nodiscard]] QPlainTextEdit* contentView() const noexcept { return content_; }
  [[nodiscard]] QPushButton* restoreButton() const noexcept { return restore_; }
  [[nodiscard]] QPushButton* diffButton() const noexcept { return diff_; }
  [[nodiscard]] QString currentArtifact() const { return currentArtifact_; }
  [[nodiscard]] int currentVersion() const;

 signals:
  void artifactSelected(const QString& id);
  void versionSelected(const QString& id, int version);
  void diffRequested(const QString& id, int from, int to);
  void restoreRequested(const QString& id, int version);

 private:
  void updateButtons();

  QListWidget* artifacts_;
  QListWidget* versions_;
  QLabel* provenance_;
  QPlainTextEdit* content_;
  QPushButton* diff_;
  QPushButton* restore_;
  QString currentArtifact_;
  std::vector<ArtifactVersionRow> versionRows_;
};

// Project settings (spec 9.1): properties, instructions, permissions, limits, skills, MCP servers, folders.
struct ProjectSettingsData {
  QString id;
  QString name;
  QString description;
  QString instructions;
  QString defaultModel;
  QString folderPath;  // read-only
  QString permissionTemplate;
  bool trustTaintedContext = false;
  int maxAgents = 8;
  int maxParallelTasks = 4;
  int maxAgentDepth = 2;
  int maxToolCallsPerAgent = 200;
  int maxAgentMinutes = 30;
  int maxTokensPerAgentK = 500;  // thousands
  int toolCallsPerMinute = 60;
  struct Item {
    QString name;
    bool enabled = false;
    QString note;  // e.g. "imported, untrusted"
    bool checkable = true;
  };
  std::vector<Item> skills;
  std::vector<Item> mcpServers;
  QStringList folders;
};

class ProjectSettingsPage final : public QWidget {
  Q_OBJECT

 public:
  explicit ProjectSettingsPage(QWidget* parent = nullptr);
  void setData(const ProjectSettingsData& data);
  [[nodiscard]] ProjectSettingsData data() const;

  [[nodiscard]] QLineEdit* nameField() const noexcept { return name_; }
  [[nodiscard]] QPlainTextEdit* instructionsField() const noexcept { return instructions_; }
  [[nodiscard]] QListWidget* skillList() const noexcept { return skills_; }
  [[nodiscard]] QListWidget* mcpList() const noexcept { return mcp_; }
  [[nodiscard]] QComboBox* templateBox() const noexcept { return template_; }
  [[nodiscard]] QCheckBox* trustTaintedBox() const noexcept { return trustTainted_; }
  [[nodiscard]] QPushButton* saveButton() const noexcept { return save_; }

 signals:
  void saveRequested(const od::ui::ProjectSettingsData& data);
  void exportRequested(const QString& id);

 private:
  QString id_;
  QLineEdit* name_;
  QLineEdit* description_;
  QLineEdit* model_;
  QLabel* folder_;
  QPlainTextEdit* instructions_;
  QComboBox* template_;
  QCheckBox* trustTainted_;
  QSpinBox* maxAgents_;
  QSpinBox* maxParallel_;
  QSpinBox* maxDepth_;
  QSpinBox* maxToolCalls_;
  QSpinBox* maxMinutes_;
  QSpinBox* maxTokensK_;
  QSpinBox* rate_;
  QListWidget* skills_;
  QListWidget* mcp_;
  QListWidget* folders_;
  QPushButton* save_;
  std::vector<ProjectSettingsData::Item> skillItems_;
  std::vector<ProjectSettingsData::Item> mcpItems_;
};

}  // namespace od::ui
