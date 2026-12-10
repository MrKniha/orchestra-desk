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

namespace od::ui {

class MascotWidget;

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

 private:
  void showContextMenu(const QPoint& pos);
  void askRename(const QString& id, const QString& current);
  void askDelete(const QString& id, const QString& title);

  MascotWidget* mascot_;
  QPushButton* newChat_;
  QLineEdit* search_;
  QTimer* searchDebounce_;
  QListView* chats_;
  QListWidget* results_;
  QPushButton* theme_;
};

}  // namespace od::ui
