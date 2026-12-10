#include "od/ui/activity/ActivityPanel.hpp"

#include <QComboBox>
#include <QDateTime>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QListView>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QSplitter>
#include <QStyledItemDelegate>
#include <QSyntaxHighlighter>
#include <QVBoxLayout>

namespace od::ui {
namespace {

QString icon(const QString& type) {
  if (type == QLatin1String("tool_call") || type == QLatin1String("tool_result")) return QStringLiteral("🔧");
  if (type == QLatin1String("file_change")) return QStringLiteral("📄");
  if (type.startsWith(QLatin1String("permission"))) return QStringLiteral("🔐");
  if (type == QLatin1String("message")) return QStringLiteral("💬");
  if (type == QLatin1String("error")) return QStringLiteral("⚠");
  if (type == QLatin1String("kill_switch")) return QStringLiteral("⛔");
  if (type == QLatin1String("model_reasoned")) return QStringLiteral("💭");
  return QStringLiteral("•");
}

QColor statusColor(const QString& status) {
  if (status == QLatin1String("ok")) return {0x2e, 0x7d, 0x32};
  if (status == QLatin1String("error")) return {0xc6, 0x28, 0x28};
  if (status == QLatin1String("awaiting_approval")) return {0xb2, 0x5e, 0x00};
  if (status == QLatin1String("cancelled")) return {0x75, 0x75, 0x75};
  return {0x15, 0x65, 0xc0};  // pending, running
}

QString prettyJson(const QString& text) {
  const auto doc = QJsonDocument::fromJson(text.toUtf8());
  return doc.isNull() ? text : QString::fromUtf8(doc.toJson(QJsonDocument::Indented));
}

// One row: icon, time, summary, duration, status pill (the status is also written out, not colour only).
class RowDelegate final : public QStyledItemDelegate {
 public:
  using QStyledItemDelegate::QStyledItemDelegate;

  void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
    QStyleOptionViewItem opt = option;
    initStyleOption(&opt, index);
    const QString status = index.data(ActivityStatusRole).toString();
    const auto us = index.data(ActivityTimeRole).toLongLong();
    const QString time = QDateTime::fromMSecsSinceEpoch(us / 1000).toString(QStringLiteral("HH:mm:ss"));
    const QVariant duration = index.data(ActivityDurationRole);
    opt.text = icon(index.data(ActivityTypeRole).toString()) + QStringLiteral("  ") + time + QStringLiteral("  ") +
               opt.text + (duration.isValid() ? QStringLiteral("  (%1 ms)").arg(duration.toLongLong()) : QString());
    const QFontMetrics fm(opt.font);
    const int pillWidth = fm.horizontalAdvance(status) + 12;
    QRect pill(opt.rect.right() - pillWidth - 4, opt.rect.center().y() - fm.height() / 2 - 1, pillWidth,
               fm.height() + 2);
    opt.rect.setRight(pill.left() - 4);
    QStyledItemDelegate::paint(p, opt, {});  // text from opt, no index re-read
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    p->setPen(Qt::NoPen);
    p->setBrush(statusColor(status));
    p->drawRoundedRect(pill, 6, 6);
    p->setPen(Qt::white);
    p->drawText(pill, Qt::AlignCenter, status);
    p->restore();
  }
};

class DiffHighlighter final : public QSyntaxHighlighter {
 public:
  using QSyntaxHighlighter::QSyntaxHighlighter;

 protected:
  void highlightBlock(const QString& line) override {
    QTextCharFormat f;
    if (line.startsWith(QLatin1String("@@"))) {
      f.setForeground(QColor(0x15, 0x65, 0xc0));
    } else if (line.startsWith(QLatin1Char('+')) && !line.startsWith(QLatin1String("+++"))) {
      f.setForeground(QColor(0x2e, 0x7d, 0x32));
    } else if (line.startsWith(QLatin1Char('-')) && !line.startsWith(QLatin1String("---"))) {
      f.setForeground(QColor(0xc6, 0x28, 0x28));
    } else {
      return;
    }
    setFormat(0, static_cast<int>(line.size()), f);
  }
};

QPlainTextEdit* monoBox(QWidget* parent) {
  auto* box = new QPlainTextEdit(parent);
  box->setReadOnly(true);
  box->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
  box->setLineWrapMode(QPlainTextEdit::NoWrap);
  return box;
}

}  // namespace

void ActivityFilter::setType(const QString& type) {
  type_ = type;
  invalidateFilter();
}

void ActivityFilter::setStatus(const QString& status) {
  status_ = status;
  invalidateFilter();
}

void ActivityFilter::setText(const QString& text) {
  text_ = text.trimmed();
  invalidateFilter();
}

void ActivityFilter::setAgent(const QString& agentId) {
  agent_ = agentId;
  invalidateFilter();
}

void ActivityFilter::setTask(const QString& taskId) {
  task_ = taskId;
  invalidateFilter();
}

bool ActivityFilter::filterAcceptsRow(int sourceRow, const QModelIndex& sourceParent) const {
  const QModelIndex i = sourceModel()->index(sourceRow, 0, sourceParent);
  if (!agent_.isEmpty() && i.data(ActivityAgentRole).toString() != agent_) {
    return false;
  }
  if (!task_.isEmpty() && i.data(ActivityTaskRole).toString() != task_) {
    return false;
  }
  if (!type_.isEmpty() && i.data(ActivityTypeRole).toString() != type_) {
    return false;
  }
  if (!status_.isEmpty() && i.data(ActivityStatusRole).toString() != status_) {
    return false;
  }
  if (text_.isEmpty()) {
    return true;
  }
  for (const int role : {int(ActivitySummaryRole), int(ActivityInputRole), int(ActivityOutputRole)}) {
    if (i.data(role).toString().contains(text_, Qt::CaseInsensitive)) {
      return true;
    }
  }
  return false;
}

ActivityPanel::ActivityPanel(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("ActivityPanel"));
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(4, 4, 4, 4);

  auto* filters = new QHBoxLayout;
  type_ = new QComboBox(this);
  type_->setAccessibleName(tr("Filter by type"));
  type_->addItem(tr("All types"), QString());
  for (const auto& [label, value] :
       {std::pair{tr("Tool calls"), "tool_call"}, std::pair{tr("File changes"), "file_change"},
        std::pair{tr("Permission requests"), "permission_request"},
        std::pair{tr("Permission decisions"), "permission_decision"}, std::pair{tr("Messages"), "message"},
        std::pair{tr("Plans"), "plan"}, std::pair{tr("Handoffs"), "handoff"},
        std::pair{tr("Agent states"), "agent_state_change"}, std::pair{tr("MCP requests"), "mcp_request"},
        std::pair{tr("Errors"), "error"}, std::pair{tr("Kill switch"), "kill_switch"}}) {
    type_->addItem(label, QString::fromLatin1(value));
  }
  status_ = new QComboBox(this);
  status_->setAccessibleName(tr("Filter by status"));
  status_->addItem(tr("Any status"), QString());
  for (const char* s : {"ok", "error", "running", "awaiting_approval", "cancelled"}) {
    status_->addItem(QString::fromLatin1(s), QString::fromLatin1(s));
  }
  search_ = new QLineEdit(this);
  search_->setPlaceholderText(tr("Search activity"));
  search_->setAccessibleName(tr("Search activity"));
  search_->setClearButtonEnabled(true);
  scope_ = new QComboBox(this);
  scope_->setObjectName(QStringLiteral("ActivityScope"));
  scope_->setAccessibleName(tr("Show activity of"));
  scope_->addItems({tr("Whole project"), tr("Selected agent"), tr("Selected task")});
  filters->addWidget(type_);
  filters->addWidget(status_);
  layout->addLayout(filters);
  auto* second = new QHBoxLayout;
  second->addWidget(scope_);
  second->addWidget(search_, 1);
  layout->addLayout(second);

  live_ = new QPushButton(tr("Resume live"), this);
  live_->setObjectName(QStringLiteral("ResumeLive"));
  live_->setVisible(false);
  layout->addWidget(live_);

  auto* split = new QSplitter(Qt::Vertical, this);
  list_ = new QListView(split);
  list_->setObjectName(QStringLiteral("ActivityList"));
  list_->setAccessibleName(tr("Activity timeline"));
  list_->setUniformItemSizes(true);  // keeps scrolling smooth with 100k rows
  list_->setItemDelegate(new RowDelegate(list_));
  list_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  auto* detailBox = new QWidget(split);
  auto* detailLayout = new QVBoxLayout(detailBox);
  detailLayout->setContentsMargins(0, 0, 0, 0);
  details_ = monoBox(detailBox);
  details_->setObjectName(QStringLiteral("ActivityDetails"));
  details_->setAccessibleName(tr("Event details"));
  diff_ = monoBox(detailBox);
  diff_->setObjectName(QStringLiteral("ActivityDiff"));
  diff_->setAccessibleName(tr("Diff"));
  diff_->setVisible(false);
  new DiffHighlighter(diff_->document());
  detailLayout->addWidget(details_);
  detailLayout->addWidget(diff_);
  split->setStretchFactor(0, 3);
  split->setStretchFactor(1, 2);
  layout->addWidget(split, 1);

  filter_ = new ActivityFilter(this);
  list_->setModel(filter_);
  connect(type_, &QComboBox::currentIndexChanged, this, [this] { filter_->setType(type_->currentData().toString()); });
  connect(status_, &QComboBox::currentIndexChanged, this,
          [this] { filter_->setStatus(status_->currentData().toString()); });
  connect(search_, &QLineEdit::textChanged, filter_, &ActivityFilter::setText);
  connect(scope_, &QComboBox::currentIndexChanged, this, [this] { applyScope(); });
  connect(list_->verticalScrollBar(), &QScrollBar::valueChanged, this,
          [this](int value) { live_->setVisible(value > 0); });
  connect(live_, &QPushButton::clicked, list_, &QListView::scrollToTop);
}

void ActivityPanel::setSelection(const QString& agentId, const QString& taskId) {
  selectedAgent_ = agentId;
  selectedTask_ = taskId;
  applyScope();
}

void ActivityPanel::setScope(Scope scope) {
  scope_->setCurrentIndex(scope);  // applies through currentIndexChanged
  applyScope();
}

void ActivityPanel::applyScope() {
  const int scope = scope_->currentIndex();
  filter_->setAgent(scope == SelectedAgent ? selectedAgent_ : QString());
  filter_->setTask(scope == SelectedTask ? selectedTask_ : QString());
}

void ActivityPanel::setModel(QAbstractItemModel* model) {
  filter_->setSourceModel(model);
  connect(list_->selectionModel(), &QItemSelectionModel::currentChanged, this,
          [this](const QModelIndex& current) { showDetails(current); });
  // While looking at history, new rows on top must not move what the user is reading.
  connect(model, &QAbstractItemModel::rowsAboutToBeInserted, this, [this](const QModelIndex&, int first) {
    if (first == 0 && list_->verticalScrollBar()->value() > 0) {
      list_->setProperty("odKeep", list_->verticalScrollBar()->value());
    }
  });
  connect(model, &QAbstractItemModel::rowsInserted, this, [this](const QModelIndex&, int first, int last) {
    const QVariant keep = list_->property("odKeep");
    if (first == 0 && keep.isValid()) {
      list_->setProperty("odKeep", QVariant());
      list_->verticalScrollBar()->setValue(keep.toInt() + (last - first + 1));
    }
  });
  if (model->canFetchMore({})) {
    model->fetchMore({});
  }
}

QString ActivityPanel::formatDetails(const QModelIndex& index) {
  if (!index.isValid()) {
    return {};
  }
  const QString type = index.data(ActivityTypeRole).toString();
  QString out = index.data(ActivitySummaryRole).toString() + QLatin1Char('\n');
  out += tr("Type: %1   Status: %2").arg(type, index.data(ActivityStatusRole).toString()) + QLatin1Char('\n');
  out += tr("Time: %1")
             .arg(QDateTime::fromMSecsSinceEpoch(index.data(ActivityTimeRole).toLongLong() / 1000)
                      .toString(Qt::ISODateWithMs));
  if (const QVariant d = index.data(ActivityDurationRole); d.isValid()) {
    out += tr("   Duration: %1 ms").arg(d.toLongLong());
  }
  out += QLatin1Char('\n');
  for (const auto& [label, role] :
       {std::pair{tr("Agent"), int(ActivityAgentRole)}, std::pair{tr("Task"), int(ActivityTaskRole)}}) {
    if (const QString v = index.data(role).toString(); !v.isEmpty()) {
      out += label + QStringLiteral(": ") + v + QLatin1Char('\n');
    }
  }
  if (index.data(ActivityUntrustedRole).toBool()) {
    out += tr("Trust: untrusted content") + QLatin1Char('\n');
  }
  if (type == QLatin1String("model_reasoned")) {
    return out;  // spec 5.7.3: never any reasoning content
  }
  for (const auto& [label, role] :
       {std::pair{tr("Input"), int(ActivityInputRole)}, std::pair{tr("Output"), int(ActivityOutputRole)}}) {
    QString v = index.data(role).toString();
    if (v.isEmpty() || v == QLatin1String("{}") || v == QLatin1String("null")) {
      continue;
    }
    if (role == ActivityOutputRole && !diffOf(index).isEmpty()) {
      auto obj = QJsonDocument::fromJson(v.toUtf8()).object();
      obj.remove(QStringLiteral("diff"));  // shown below with colours
      v = QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));
    }
    out += QLatin1Char('\n') + label + QStringLiteral(":\n") + prettyJson(v);
  }
  return out;
}

QString ActivityPanel::diffOf(const QModelIndex& index) {
  const auto doc = QJsonDocument::fromJson(index.data(ActivityOutputRole).toString().toUtf8());
  return doc.isObject() ? doc.object().value(QStringLiteral("diff")).toString() : QString();
}

void ActivityPanel::showDetails(const QModelIndex& index) {
  details_->setPlainText(formatDetails(index));
  const QString d = diffOf(index);
  diff_->setPlainText(d);
  diff_->setVisible(!d.isEmpty());
}

}  // namespace od::ui
