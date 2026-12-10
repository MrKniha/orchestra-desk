#pragma once

#include <vector>

#include <QWidget>

#include "od/core/chat/Chat.hpp"

class QLineEdit;
class QListView;
class QListWidget;
class QPushButton;
class QTimer;
class QAbstractItemModel;
class QCheckBox;
class QLabel;

namespace od::ui {

class MascotWidget;

// One row of the Projects section (spec 5.2.4).
struct ProjectRow {
  QString id;
  QString name;
  bool archived = false;
  QString status = QStringLiteral("idle");  // idle | running | waiting | error
};

// Left sidebar (spec 5.2): mascot, new chat/project, search, Projects (M7), chats by time, footer.
class Sidebar final : public QWidget {
  Q_OBJECT

 public:
  static constexpr int kIdRole = Qt::UserRole + 1;
  static constexpr int kIsHeaderRole = Qt::UserRole + 2;
  static constexpr int kPinnedRole = Qt::UserRole + 3;

  explicit Sidebar(QWidget* parent = nullptr);

  void setConversationModel(QAbstractItemModel* model);
  void selectConversation(const QString& id);
  void setSearchResults(const QString& query, const std::vector<core::chat::SearchHit>& hits);
  // Archived rows are shown only with "Show archived".
  void setProjects(const std::vector<ProjectRow>& projects);
  // The chats list shows this project's chats; empty id = standalone chats.
  void setActiveProject(const QString& id, const QString& name);
  [[nodiscard]] QListWidget* projectList() const noexcept { return projects_; }
  [[nodiscard]] QPushButton* newProjectButton() const noexcept { return newProject_; }
  [[nodiscard]] QCheckBox* showArchivedBox() const noexcept { return showArchived_; }
  [[nodiscard]] QWidget* projectBar() const noexcept { return projectBar_; }
  // Opens the project menu for a row (also used by tests).
  void showProjectMenu(const QString& id, const QPoint& globalPos);

  [[nodiscard]] MascotWidget* mascot() const noexcept { return mascot_; }
  [[nodiscard]] QLineEdit* searchField() const noexcept { return search_; }
  [[nodiscard]] QListView* chatList() const noexcept { return chats_; }
  [[nodiscard]] QListWidget* searchResultsList() const noexcept { return results_; }
  [[nodiscard]] QPushButton* newChatButton() const noexcept { return newChat_; }
  [[nodiscard]] QPushButton* themeButton() const noexcept { return theme_; }

 signals:
  void newChatRequested();
  void conversationActivated(const QString& id);
  void renameRequested(const QString& id, const QString& title);
  void pinRequested(const QString& id, bool pinned);
  void deleteRequested(const QString& id);
  void searchRequested(const QString& text);
  void themeToggleRequested();
  void settingsRequested();
  void skillsRequested();
  void mcpRequested();
  void newProjectRequested();
  void importProjectRequested();
  void projectActivated(const QString& id);
  void projectCloseRequested();
  void projectRenameRequested(const QString& id, const QString& name);
  void projectArchiveRequested(const QString& id, bool archived);
  void projectExportRequested(const QString& id);
  void projectSettingsRequested(const QString& id);
  void projectDeleteRequested(const QString& id);  // after two confirmations (spec 9.1)

 private:
  void showContextMenu(const QPoint& pos);
  void askRename(const QString& id, const QString& current);
  void askDelete(const QString& id, const QString& title);
  void askDeleteProject(const QString& id, const QString& name);
  void refillProjects();

  MascotWidget* mascot_;
  QPushButton* newChat_;
  QLineEdit* search_;
  QTimer* searchDebounce_;
  QListView* chats_;
  QListWidget* results_;
  QPushButton* theme_;
  QPushButton* newProject_ = nullptr;
  QListWidget* projects_ = nullptr;
  QLabel* noProjects_ = nullptr;
  QCheckBox* showArchived_ = nullptr;
  QWidget* projectBar_ = nullptr;
  QLabel* projectName_ = nullptr;
  QLabel* chatsHeader_ = nullptr;
  std::vector<ProjectRow> projectRows_;
  QString activeProject_;
};

}  // namespace od::ui
