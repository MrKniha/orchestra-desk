#pragma once

#include <memory>

#include <QCache>
#include <QListView>
#include <QStyledItemDelegate>

#include "od/ui/markdown/MarkdownRenderer.hpp"
#include "od/ui/theme/Theme.hpp"

class QPushButton;

namespace od::ui {

// Item roles the chat view reads (the model lives in the app layer).
namespace chatroles {
inline constexpr int Id = Qt::UserRole + 1;
inline constexpr int Role = Qt::UserRole + 2;
inline constexpr int Text = Qt::UserRole + 3;
inline constexpr int SiblingIndex = Qt::UserRole + 5;
inline constexpr int SiblingCount = Qt::UserRole + 6;
}  // namespace chatroles

// Paints one message: user messages as a right-aligned bubble, assistant messages full width.
// Rendered Markdown documents are cached (LRU by text hash, width and theme, spec 12.2.3).
class MessageDelegate final : public QStyledItemDelegate {
  Q_OBJECT

 public:
  explicit MessageDelegate(QObject* parent = nullptr);

  void setTokens(const DesignTokens& tokens);
  void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
  [[nodiscard]] QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override;

  // Anchor under a point (view coordinates), or empty.
  [[nodiscard]] QString anchorAt(const QStyleOptionViewItem& option, const QModelIndex& index, const QPoint& pos) const;
  [[nodiscard]] QString codeBlock(const QModelIndex& index, int width, int n) const;

  static constexpr int kMargin = 12;

 private:
  struct Layout {
    QRect bubble;
    QPoint docOrigin;
    int docWidth;
  };
  [[nodiscard]] Layout layoutFor(const QRect& rect, bool user, const QSizeF& docSize) const;
  [[nodiscard]] markdown::RenderedMarkdown* rendered(const QModelIndex& index, int docWidth, const QFont& font) const;
  [[nodiscard]] static int docWidthFor(int viewWidth, bool user);

  DesignTokens tokens_;
  mutable QCache<QString, markdown::RenderedMarkdown> cache_{200};
};

// Virtualised message list (QListView + delegate, spec 5.3.1). Follows new content while the
// user is at the bottom; otherwise shows a "New ↓" button (spec 5.3.3).
class ChatView final : public QListView {
  Q_OBJECT

 public:
  explicit ChatView(QWidget* parent = nullptr);

  void setTokens(const DesignTokens& tokens);
  [[nodiscard]] bool isFollowing() const noexcept { return follow_; }
  [[nodiscard]] QPushButton* newContentButton() const noexcept { return newButton_; }
  void setModel(QAbstractItemModel* model) override;

 signals:
  void editRequested(const QString& messageId, const QString& currentText);
  void branchSwitchRequested(const QString& messageId, int delta);
  void imageLoadRequested(const QString& url);

 protected:
  void mouseReleaseEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void contextMenuEvent(QContextMenuEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;

 private:
  void onContentGrew();
  void scrollToEnd();
  void handleAnchor(const QModelIndex& index, const QString& anchor);

  MessageDelegate* delegate_;
  QPushButton* newButton_;
  bool follow_ = true;
};

}  // namespace od::ui
