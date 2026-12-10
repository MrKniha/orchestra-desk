#include "od/ui/chat/ChatView.hpp"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDesktopServices>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QPixmapCache>
#include <QPushButton>
#include <QScrollBar>
#include <QTextDocument>
#include <QUrl>

namespace od::ui {

namespace {
constexpr int kBubblePad = 10;
constexpr int kMaxContentWidth = 820;
constexpr int kBranchBarHeight = 18;
constexpr int kMaxPixmapHeight = 4096;  // taller parts (huge code blocks) are drawn directly
constexpr int kPixmapCacheKb = 64 * 1024;

bool isUser(const QModelIndex& index) {
  return index.data(chatroles::Role).toString() == u"user";
}
}  // namespace

// ---- MessageDelegate ----

MessageDelegate::MessageDelegate(QObject* parent) : QStyledItemDelegate(parent), tokens_(tokensFor(false)) {
  // A full-screen chat at 2x scale needs more than Qt's default 10 MB of paragraph pixmaps.
  QPixmapCache::setCacheLimit(std::max(QPixmapCache::cacheLimit(), kPixmapCacheKb));
}

void MessageDelegate::setTokens(const DesignTokens& tokens) {
  tokens_ = tokens;
  cache_.clear();
  segments_.clear();
  QPixmapCache::clear();  // colors may change without changing the cache keys
}

int MessageDelegate::docWidthFor(int viewWidth, bool user) {
  const int content = std::min(kMaxContentWidth, viewWidth - 2 * kMargin);
  return std::max(80, user ? content * 3 / 4 - 2 * kBubblePad : content - 2 * kBubblePad);
}

QStringList markdownSegments(const QString& text) {
  QStringList out;
  QStringList current;
  bool hasContent = false;
  QString fence;  // the opening fence while inside fenced code
  bool blankBefore = false;
  for (const QString& line : text.split(u'\n')) {
    const QString trimmed = line.trimmed();
    if (fence.isEmpty() && blankBefore && hasContent && !line.isEmpty() && !line.front().isSpace()) {
      out.push_back(current.join(u'\n'));
      current.clear();
      hasContent = false;
    }
    current.push_back(line);
    hasContent = hasContent || !trimmed.isEmpty();
    if (fence.isEmpty()) {
      if (trimmed.startsWith(QLatin1String("```")) || trimmed.startsWith(QLatin1String("~~~"))) {
        fence = trimmed.left(3);
      }
    } else if (trimmed.startsWith(fence)) {
      fence.clear();
    }
    blankBefore = fence.isEmpty() && trimmed.isEmpty();
  }
  out.push_back(current.join(u'\n'));
  return out;
}

MessageDelegate::Rendered* MessageDelegate::rendered(const QModelIndex& index, int docWidth, const QFont& font) const {
  const QString text = index.data(chatroles::Text).toString();
  const QString style =
      u'/' + QString::number(docWidth) + (tokens_.dark ? u'd' : u'l') + QString::number(font.pointSizeF());
  const QString key = QString::number(qHash(text)) + u'/' + QString::number(text.size()) + style;
  if (auto* hit = cache_.object(key)) {
    return hit;
  }
  auto* r = new Rendered;
  for (const QString& segment : markdownSegments(text)) {
    const QString segKey = QString::number(qHash(segment)) + u'/' + QString::number(segment.size()) + style;
    std::shared_ptr<markdown::RenderedMarkdown> part;
    if (auto* hit = segments_.object(segKey)) {
      part = *hit;
    } else {
      part = std::make_shared<markdown::RenderedMarkdown>(markdown::renderMarkdown(segment, tokens_, font));
      part->document->setTextWidth(docWidth);
      segments_.insert(segKey, new std::shared_ptr<markdown::RenderedMarkdown>(part));
    }
    const QSizeF size = part->document->size();
    r->size = QSizeF(std::max(r->size.width(), size.width()), r->size.height() + size.height());
    r->idealWidth = std::max(r->idealWidth, part->document->idealWidth());
    r->parts.push_back(std::move(part));
    r->keys.push_back(segKey);
  }
  cache_.insert(key, r);
  return r;
}

MessageDelegate::Layout MessageDelegate::layoutFor(const QRect& rect, bool user, const QSizeF& doc) const {
  const int content = std::min(kMaxContentWidth, rect.width() - 2 * kMargin);
  const int left = rect.left() + (rect.width() - content) / 2;
  const int bw = static_cast<int>(doc.width()) + 2 * kBubblePad;
  const int bh = static_cast<int>(doc.height()) + 2 * kBubblePad;
  const QRect bubble = user ? QRect(left + content - bw, rect.top() + kMargin / 2, bw, bh)
                            : QRect(left, rect.top() + kMargin / 2, bw, bh);
  return {bubble, bubble.topLeft() + QPoint(kBubblePad, kBubblePad), static_cast<int>(doc.width())};
}

QSize MessageDelegate::sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const {
  const bool user = isUser(index);
  auto* r = rendered(index, docWidthFor(option.rect.width(), user), option.font);
  const int branch = index.data(chatroles::SiblingCount).toInt() > 1 ? kBranchBarHeight : 0;
  return {option.rect.width(), static_cast<int>(r->size.height()) + 2 * kBubblePad + kMargin + branch};
}

void MessageDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const {
  const bool user = isUser(index);
  auto* r = rendered(index, docWidthFor(option.rect.width(), user), option.font);
  QSizeF docSize = r->size;
  if (user) {
    docSize.setWidth(std::min(docSize.width(), r->idealWidth + 4));
  }
  const Layout l = layoutFor(option.rect, user, docSize);

  painter->save();
  painter->setRenderHint(QPainter::Antialiasing);
  if (user) {
    painter->setPen(Qt::NoPen);
    painter->setBrush(tokens_.userBubble);
    painter->drawRoundedRect(l.bubble, tokens_.radius, tokens_.radius);
  }
  if (option.state & QStyle::State_HasFocus) {
    painter->setPen(QPen(tokens_.accent, 2));
    painter->setBrush(Qt::NoBrush);
    painter->drawRoundedRect(l.bubble.adjusted(-2, -2, 2, 2), tokens_.radius, tokens_.radius);
  }
  painter->translate(l.docOrigin);
  QAbstractTextDocumentLayout::PaintContext ctx;
  ctx.palette.setColor(QPalette::Text, tokens_.text);
  // Only the parts inside the visible area: a long answer would otherwise be laid out and drawn whole on every frame.
  const QRectF visible =
      painter->hasClipping() ? painter->clipBoundingRect() : QRectF(option.rect.translated(-l.docOrigin));
  qreal y = 0;
  for (std::size_t i = 0; i < r->parts.size(); ++i) {
    const auto& part = r->parts[i];
    const qreal h = part->document->size().height();
    if (y + h >= visible.top() && y <= visible.bottom()) {
      painter->save();
      painter->translate(0, y);
      // Text shaping is the cost of a frame: draw each paragraph once into a pixmap and blit it afterwards, so a
      // streaming answer repaints at the speed of a copy.
      const qreal dpr = painter->device() != nullptr ? painter->device()->devicePixelRatioF() : 1.0;
      const QSize px = (part->document->size() * dpr).toSize();
      const QString pixKey = r->keys[i] + u'@' + QString::number(dpr);
      QPixmap pixmap;
      if (px.height() <= kMaxPixmapHeight && !px.isEmpty() && !QPixmapCache::find(pixKey, &pixmap)) {
        pixmap = QPixmap(px);
        pixmap.setDevicePixelRatio(dpr);
        pixmap.fill(Qt::transparent);
        QPainter p(&pixmap);
        p.setRenderHints(painter->renderHints());
        QAbstractTextDocumentLayout::PaintContext whole = ctx;
        part->document->documentLayout()->draw(&p, whole);
        p.end();
        QPixmapCache::insert(pixKey, pixmap);
      }
      if (!pixmap.isNull()) {
        painter->drawPixmap(QPointF(0, 0), pixmap);
      } else {
        ctx.clip = visible.translated(0, -y);
        part->document->documentLayout()->draw(painter, ctx);
      }
      painter->restore();
    }
    y += h;
  }
  painter->restore();

  const int count = index.data(chatroles::SiblingCount).toInt();
  if (count > 1) {
    painter->save();
    painter->setPen(tokens_.textMuted);
    const QString label = QStringLiteral("‹ %1/%2 ›").arg(index.data(chatroles::SiblingIndex).toInt()).arg(count);
    const QRect bar(l.bubble.left(), l.bubble.bottom() + 2, l.bubble.width(), kBranchBarHeight);
    painter->drawText(bar, static_cast<int>(Qt::AlignVCenter | (user ? Qt::AlignRight : Qt::AlignLeft)), label);
    painter->restore();
  }
}

QString MessageDelegate::anchorAt(const QStyleOptionViewItem& option, const QModelIndex& index,
                                  const QPoint& pos) const {
  const bool user = isUser(index);
  auto* r = rendered(index, docWidthFor(option.rect.width(), user), option.font);
  QSizeF docSize = r->size;
  if (user) {
    docSize.setWidth(std::min(docSize.width(), r->idealWidth + 4));
  }
  const Layout l = layoutFor(option.rect, user, docSize);
  const int count = index.data(chatroles::SiblingCount).toInt();
  if (count > 1) {
    const QRect bar(l.bubble.left(), l.bubble.bottom() + 2, l.bubble.width(), kBranchBarHeight);
    if (bar.contains(pos)) {
      const bool leftHalf = user ? pos.x() < bar.right() - 30 : pos.x() < bar.left() + 30;
      return leftHalf ? QStringLiteral("od-branch:-1") : QStringLiteral("od-branch:1");
    }
  }
  QPointF p = QPointF(pos - l.docOrigin);
  int codeOffset = 0;  // od-copy:<n> counts code blocks of the whole message
  for (const auto& part : r->parts) {
    const qreal h = part->document->size().height();
    if (p.y() < h) {
      QString anchor = part->document->documentLayout()->anchorAt(p);
      if (anchor.startsWith(QLatin1String("od-copy:"))) {
        anchor = QStringLiteral("od-copy:%1").arg(anchor.mid(8).toInt() + codeOffset);
      }
      return anchor;
    }
    p.ry() -= h;
    codeOffset += static_cast<int>(part->codeBlocks.size());
  }
  return {};
}

QString MessageDelegate::codeBlock(const QModelIndex& index, int width, int n) const {
  auto* r = rendered(index, docWidthFor(width, isUser(index)), QApplication::font());
  for (const auto& part : r->parts) {
    if (n >= 0 && n < part->codeBlocks.size()) {
      return part->codeBlocks[n];
    }
    n -= static_cast<int>(part->codeBlocks.size());
  }
  return {};
}

// ---- ChatView ----

ChatView::ChatView(QWidget* parent) : QListView(parent), delegate_(new MessageDelegate(this)) {
  setObjectName(QStringLiteral("ChatView"));
  setAccessibleName(tr("Conversation"));
  setItemDelegate(delegate_);
  setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  setSelectionMode(QAbstractItemView::NoSelection);
  setUniformItemSizes(false);
  setResizeMode(QListView::Adjust);
  setMouseTracking(true);
  setWordWrap(true);

  newButton_ = new QPushButton(tr("New ↓"), viewport());
  newButton_->setObjectName(QStringLiteral("PrimaryButton"));
  newButton_->setAccessibleName(tr("Scroll to new messages"));
  newButton_->hide();
  connect(newButton_, &QPushButton::clicked, this, [this] {
    follow_ = true;
    scrollToEnd();
  });

  connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int v) {
    follow_ = v >= verticalScrollBar()->maximum() - 4;
    if (follow_) {
      newButton_->hide();
    }
  });
}

void ChatView::setTokens(const DesignTokens& tokens) {
  delegate_->setTokens(tokens);
  scheduleDelayedItemsLayout();
  viewport()->update();
}

void ChatView::setModel(QAbstractItemModel* m) {
  QListView::setModel(m);
  connect(m, &QAbstractItemModel::rowsInserted, this, &ChatView::onContentGrew);
  connect(m, &QAbstractItemModel::dataChanged, this, &ChatView::onContentGrew);
  connect(m, &QAbstractItemModel::modelReset, this, [this] {
    follow_ = true;
    newButton_->hide();
    scrollToEnd();
  });
}

void ChatView::scrollToEnd() {
  // After the layout pass so new item heights are known.
  QMetaObject::invokeMethod(this, [this] { scrollToBottom(); }, Qt::QueuedConnection);
}

void ChatView::onContentGrew() {
  if (follow_) {
    scrollToEnd();
  } else {
    newButton_->adjustSize();
    newButton_->move((viewport()->width() - newButton_->width()) / 2, viewport()->height() - newButton_->height() - 12);
    newButton_->show();
  }
}

void ChatView::resizeEvent(QResizeEvent* event) {
  QListView::resizeEvent(event);
  if (newButton_->isVisible()) {
    onContentGrew();
  }
}

void ChatView::handleAnchor(const QModelIndex& index, const QString& anchor) {
  if (anchor.startsWith(markdown::kCopyScheme.toString() + u':')) {
    const int n = anchor.section(u':', 1).toInt();
    QApplication::clipboard()->setText(delegate_->codeBlock(index, viewport()->width(), n));
  } else if (anchor.startsWith(markdown::kLoadImageScheme.toString() + u':')) {
    emit imageLoadRequested(anchor.section(u':', 1));
  } else if (anchor.startsWith(u"od-branch:")) {
    emit branchSwitchRequested(index.data(chatroles::Id).toString(), anchor.section(u':', 1).toInt());
  } else {
    const QUrl url(anchor);
    if (url.scheme() == u"http" || url.scheme() == u"https" || url.scheme() == u"mailto") {
      QDesktopServices::openUrl(url);  // only on an explicit click
    }
  }
}

void ChatView::mouseReleaseEvent(QMouseEvent* event) {
  const QModelIndex index = indexAt(event->pos());
  if (index.isValid() && event->button() == Qt::LeftButton) {
    QStyleOptionViewItem opt;
    initViewItemOption(&opt);
    opt.rect = visualRect(index);
    const QString anchor = delegate_->anchorAt(opt, index, event->pos());
    if (!anchor.isEmpty()) {
      handleAnchor(index, anchor);
      return;
    }
  }
  QListView::mouseReleaseEvent(event);
}

void ChatView::mouseMoveEvent(QMouseEvent* event) {
  const QModelIndex index = indexAt(event->pos());
  bool overAnchor = false;
  if (index.isValid()) {
    QStyleOptionViewItem opt;
    initViewItemOption(&opt);
    opt.rect = visualRect(index);
    overAnchor = !delegate_->anchorAt(opt, index, event->pos()).isEmpty();
  }
  viewport()->setCursor(overAnchor ? Qt::PointingHandCursor : Qt::ArrowCursor);
  QListView::mouseMoveEvent(event);
}

void ChatView::contextMenuEvent(QContextMenuEvent* event) {
  const QModelIndex index = indexAt(event->pos());
  if (!index.isValid()) {
    return;
  }
  QMenu menu(this);
  const QString text = index.data(chatroles::Text).toString();
  const QString id = index.data(chatroles::Id).toString();
  menu.addAction(tr("Copy"), this, [text] { QApplication::clipboard()->setText(text); });
  if (index.data(chatroles::Role).toString() == u"user") {
    menu.addAction(tr("Edit and resend"), this, [this, id, text] { emit editRequested(id, text); });
  }
  if (index.data(chatroles::SiblingCount).toInt() > 1) {
    menu.addAction(tr("Previous version"), this, [this, id] { emit branchSwitchRequested(id, -1); });
    menu.addAction(tr("Next version"), this, [this, id] { emit branchSwitchRequested(id, 1); });
  }
  menu.exec(event->globalPos());
}

}  // namespace od::ui
