#include "od/ui/agents/AgentViews.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <set>

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTableView>
#include <QVBoxLayout>
#include <QWheelEvent>

#include "od/core/tools/Diff.hpp"

namespace od::ui {

using core::agents::AgentState;
using core::agents::TaskStatus;

namespace {

constexpr double kNodeW = 168;
constexpr double kNodeH = 56;
constexpr QSizeF kCell{200, 110};

QString q(const std::string& s) {
  return QString::fromStdString(s);
}

QString joined(const std::vector<std::string>& v) {
  QStringList out;
  for (const auto& s : v) out << q(s);
  return out.isEmpty() ? QObject::tr("none") : out.join(QStringLiteral(", "));
}

QString duration(qint64 ms) {
  if (ms < 0) ms = 0;
  const qint64 s = ms / 1000;
  if (s < 60) return QObject::tr("%1 s").arg(s);
  if (s < 3600) return QObject::tr("%1 min %2 s").arg(s / 60).arg(s % 60);
  return QObject::tr("%1 h %2 min").arg(s / 3600).arg((s / 60) % 60);
}

QPlainTextEdit* monoBox(QWidget* parent) {
  auto* box = new QPlainTextEdit(parent);
  box->setReadOnly(true);
  box->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
  return box;
}

QLabel* wrapLabel(QWidget* parent) {
  auto* l = new QLabel(parent);
  l->setWordWrap(true);
  l->setTextInteractionFlags(Qt::TextSelectableByMouse);
  return l;
}

const std::vector<TaskStatus> kBoardColumns = {TaskStatus::Pending,  TaskStatus::Running, TaskStatus::Blocked,
                                               TaskStatus::Paused,   TaskStatus::Done,    TaskStatus::Failed,
                                               TaskStatus::Cancelled};

}  // namespace

// ---- shared text and colours ----

QString stateText(AgentState s) {
  switch (s) {
    case AgentState::Idle:
      return QObject::tr("idle");
    case AgentState::Planning:
      return QObject::tr("planning");
    case AgentState::Running:
      return QObject::tr("running");
    case AgentState::Waiting:
      return QObject::tr("waiting");
    case AgentState::Blocked:
      return QObject::tr("blocked");
    case AgentState::NeedsApproval:
      return QObject::tr("needs approval");
    case AgentState::Paused:
      return QObject::tr("paused");
    case AgentState::Done:
      return QObject::tr("done");
    case AgentState::Error:
      return QObject::tr("error");
    case AgentState::Cancelled:
      return QObject::tr("cancelled");
  }
  return {};
}

QString statusText(TaskStatus s) {
  switch (s) {
    case TaskStatus::Pending:
      return QObject::tr("pending");
    case TaskStatus::Running:
      return QObject::tr("running");
    case TaskStatus::Done:
      return QObject::tr("done");
    case TaskStatus::Failed:
      return QObject::tr("failed");
    case TaskStatus::Cancelled:
      return QObject::tr("cancelled");
    case TaskStatus::Paused:
      return QObject::tr("paused");
    case TaskStatus::Blocked:
      return QObject::tr("blocked");
  }
  return {};
}

QColor stateColor(AgentState s, const DesignTokens& t) {
  switch (s) {
    case AgentState::Running:
    case AgentState::Planning:
      return t.link;
    case AgentState::Waiting:
    case AgentState::NeedsApproval:
    case AgentState::Blocked:
      return t.warning;
    case AgentState::Done:
      return t.success;
    case AgentState::Error:
      return t.danger;
    case AgentState::Idle:
    case AgentState::Paused:
    case AgentState::Cancelled:
      break;
  }
  return t.textMuted;
}

QColor statusColor(TaskStatus s, const DesignTokens& t) {
  switch (s) {
    case TaskStatus::Running:
      return t.link;
    case TaskStatus::Blocked:
      return t.warning;
    case TaskStatus::Done:
      return t.success;
    case TaskStatus::Failed:
      return t.danger;
    case TaskStatus::Pending:
    case TaskStatus::Paused:
    case TaskStatus::Cancelled:
      break;
  }
  return t.textMuted;
}

MascotState orchestratorState(const std::vector<AgentInfo>& agents, bool generating) {
  MascotInputs in;
  in.generating = generating;
  for (const auto& a : agents) {
    if (a.state == AgentState::NeedsApproval) ++in.pendingApprovals;
    if (a.state == AgentState::Running || a.state == AgentState::Planning) ++in.agentsRunning;
  }
  return mascotStateFor(in);
}

// ---- layout ----

std::map<QString, QPointF> layeredLayout(const QStringList& nodes, const std::vector<GraphEdge>& edges, QSizeF cell) {
  std::map<QString, std::vector<QString>> children;
  const std::set<QString> known(nodes.begin(), nodes.end());
  for (const auto& e : edges) {
    if (e.kind == EdgeKind::Message || !known.contains(e.from) || !known.contains(e.to) || e.from == e.to) continue;
    children[e.from].push_back(e.to);
  }
  // Drop back edges (depth-first from the nodes in their order), so the rest is a DAG.
  std::map<QString, std::vector<QString>> parents;
  std::set<QString> done;
  std::set<QString> onStack;
  std::function<void(const QString&)> visit = [&](const QString& n) {
    onStack.insert(n);
    for (const auto& c : children[n]) {
      if (onStack.contains(c)) continue;  // back edge: ignored for layering
      parents[c].push_back(n);
      if (!done.contains(c)) visit(c);
    }
    onStack.erase(n);
    done.insert(n);
  };
  for (const auto& n : nodes) {
    if (!done.contains(n)) visit(n);
  }
  // Longest path from the roots.
  std::map<QString, int> layer;
  std::function<int(const QString&)> depth = [&](const QString& n) -> int {
    if (auto it = layer.find(n); it != layer.end()) return it->second;
    int d = 0;
    for (const auto& p : parents[n]) d = std::max(d, depth(p) + 1);
    layer[n] = d;
    return d;
  };
  int maxLayer = 0;
  for (const auto& n : nodes) maxLayer = std::max(maxLayer, depth(n));

  std::vector<std::vector<QString>> rows(static_cast<std::size_t>(maxLayer) + 1);
  for (const auto& n : nodes) rows[static_cast<std::size_t>(layer[n])].push_back(n);  // input order is stable
  std::map<QString, double> x;
  std::size_t widest = 0;
  for (const auto& r : rows) widest = std::max(widest, r.size());
  for (auto& row : rows) {
    // Barycentre of the parents already placed; roots keep their order.
    std::vector<std::pair<double, QString>> keyed;
    for (std::size_t i = 0; i < row.size(); ++i) {
      double sum = 0;
      int count = 0;
      for (const auto& p : parents[row[i]]) {
        if (auto it = x.find(p); it != x.end()) {
          sum += it->second;
          ++count;
        }
      }
      keyed.emplace_back(count > 0 ? sum / count : static_cast<double>(i), row[i]);
    }
    std::stable_sort(keyed.begin(), keyed.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    const double offset = (static_cast<double>(widest) - static_cast<double>(keyed.size())) / 2.0;
    for (std::size_t i = 0; i < keyed.size(); ++i) {
      x[keyed[i].second] = offset + static_cast<double>(i);
      row[i] = keyed[i].second;
    }
  }
  std::map<QString, QPointF> out;
  for (const auto& n : nodes) out[n] = QPointF(x[n] * cell.width(), layer[n] * cell.height());
  return out;
}

// ---- AgentGraphView ----

AgentGraphView::AgentGraphView(QWidget* parent) : QWidget(parent), tokens_(tokensFor(false)) {
  setObjectName(QStringLiteral("AgentGraph"));
  setAccessibleName(tr("Agent graph"));
  setAccessibleDescription(tr("The orchestrator and its agents. Click an agent to open its details."));
  setFocusPolicy(Qt::StrongFocus);
  setMinimumSize(240, 160);
  setMouseTracking(false);
}

void AgentGraphView::setTokens(const DesignTokens& tokens) {
  tokens_ = tokens;
  update();
}

void AgentGraphView::setGraph(std::vector<AgentInfo> agents, std::vector<GraphEdge> edges, MascotState orchestrator) {
  agents_ = std::move(agents);
  edges_ = std::move(edges);
  orchestrator_ = orchestrator;
  QStringList nodes{QString::fromLatin1(kOrchestratorId)};
  for (const auto& a : agents_) nodes << a.id;
  layout_ = layeredLayout(nodes, edges_, kCell);
  if (!userMoved_) fit();
  update();
}

void AgentGraphView::setSelected(const QString& agentId) {
  selected_ = agentId;
  update();
}

void AgentGraphView::fit() {
  if (layout_.empty()) return;
  double minX = 1e9;
  double minY = 1e9;
  double maxX = -1e9;
  double maxY = -1e9;
  for (const auto& [id, p] : layout_) {
    minX = std::min(minX, p.x());
    minY = std::min(minY, p.y());
    maxX = std::max(maxX, p.x());
    maxY = std::max(maxY, p.y());
  }
  const double w = maxX - minX + kNodeW + 40;
  const double h = maxY - minY + kNodeH + 40;
  zoom_ = std::clamp(std::min(width() / w, height() / h), 0.3, 1.5);
  const QPointF center((minX + maxX) / 2, (minY + maxY) / 2);
  pan_ = QPointF(width() / 2.0, height() / 2.0) - center * zoom_;
  userMoved_ = false;
  update();
}

QPointF AgentGraphView::toWidget(QPointF scene) const {
  return scene * zoom_ + pan_;
}

QPointF AgentGraphView::toScene(QPointF widget) const {
  return (widget - pan_) / zoom_;
}

std::optional<QPointF> AgentGraphView::nodeCenter(const QString& agentId) const {
  const auto it = layout_.find(agentId.isEmpty() ? QString::fromLatin1(kOrchestratorId) : agentId);
  if (it == layout_.end()) return std::nullopt;
  return toWidget(it->second);
}

QString AgentGraphView::agentAt(QPointF widgetPos) const {
  const QPointF s = toScene(widgetPos);
  for (const auto& [id, p] : layout_) {
    if (QRectF(p.x() - kNodeW / 2, p.y() - kNodeH / 2, kNodeW, kNodeH).contains(s)) return id;
  }
  return {};
}

void AgentGraphView::paintEvent(QPaintEvent* /*event*/) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  p.fillRect(rect(), tokens_.background);
  if (agents_.empty()) {
    p.setPen(tokens_.textMuted);
    p.drawText(rect().adjusted(12, 12, -12, -12), Qt::AlignCenter | Qt::TextWordWrap,
               tr("No agents yet. Ask the project chat for a plan; the agents it starts appear here."));
  }
  p.translate(pan_);
  p.scale(zoom_, zoom_);

  // Edges first, under the nodes. Several edges between one pair are drawn once per kind, slightly apart.
  std::map<std::pair<QString, QString>, int> seen;
  for (const auto& e : edges_) {
    const auto a = layout_.find(e.from);
    const auto b = layout_.find(e.to);
    if (a == layout_.end() || b == layout_.end() || e.from == e.to) continue;
    const int n = seen[{e.from, e.to}]++;
    const QPointF shift(n * 8.0, 0);
    const QPointF from = a->second + QPointF(0, kNodeH / 2) + shift;
    const QPointF to = b->second - QPointF(0, kNodeH / 2) + shift;
    QPen pen(e.kind == EdgeKind::Message ? tokens_.textMuted : tokens_.border.darker(130), 1.5);
    if (e.kind == EdgeKind::Message) pen.setStyle(Qt::DashLine);
    p.setPen(pen);
    QPointF start = from;
    QPointF end = to;
    if (e.kind == EdgeKind::Message && a->second.y() >= b->second.y()) {  // sideways or upwards: side to side
      start = a->second + QPointF(kNodeW / 2, 0);
      end = b->second + QPointF(kNodeW / 2, 0);
    }
    QPainterPath path(start);
    const double bend = std::abs(end.y() - start.y()) / 2 + 20;
    path.cubicTo(start + QPointF(e.kind == EdgeKind::Message ? bend : 0, bend / 2),
                 end - QPointF(e.kind == EdgeKind::Message ? -bend : 0, bend / 2), end);
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);
    // Arrow head.
    const QPointF dir = path.pointAtPercent(1.0) - path.pointAtPercent(0.95);
    const double len = std::hypot(dir.x(), dir.y());
    if (len > 0) {
      const QPointF u = dir / len;
      const QPointF nrm(-u.y(), u.x());
      p.setBrush(pen.color());
      p.setPen(Qt::NoPen);
      p.drawPolygon(QPolygonF({end, end - u * 9 + nrm * 4, end - u * 9 - nrm * 4}));
    }
    const QString label = e.kind == EdgeKind::Spawn     ? tr("spawn")
                          : e.kind == EdgeKind::Handoff ? tr("handoff")
                                                        : tr("message");
    QFont f = font();
    f.setPointSizeF(f.pointSizeF() * 0.8);
    p.setFont(f);
    p.setPen(tokens_.textMuted);
    p.drawText(path.pointAtPercent(0.5) + QPointF(4, 0), label);
  }

  // Nodes.
  const auto drawNode = [&](const QString& id, const QString& title, const QString& subtitle, const QColor& color,
                            bool orchestrator) {
    const auto it = layout_.find(id);
    if (it == layout_.end()) return;
    const QRectF r(it->second.x() - kNodeW / 2, it->second.y() - kNodeH / 2, kNodeW, kNodeH);
    p.setPen(QPen(id == selected_ ? tokens_.accent : color, id == selected_ ? 3 : 1.5));
    p.setBrush(tokens_.surface);
    p.drawRoundedRect(r, 10, 10);
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawRoundedRect(QRectF(r.left(), r.top(), 6, r.height()), 3, 3);  // state stripe
    double textLeft = r.left() + 14;
    if (orchestrator) {
      paintMascot(p, QRectF(r.left() + 10, r.top() + 10, 36, 36), basePose(orchestrator_, tokens_), tokens_);
      textLeft += 40;
    }
    QFont f = font();
    f.setBold(true);
    p.setFont(f);
    p.setPen(tokens_.text);
    const QRectF tr1(textLeft, r.top() + 6, r.right() - textLeft - 6, r.height() / 2 - 4);
    p.drawText(tr1, Qt::AlignLeft | Qt::AlignVCenter,
               QFontMetrics(f).elidedText(title, Qt::ElideRight, static_cast<int>(tr1.width())));
    f.setBold(false);
    p.setFont(f);
    p.setPen(tokens_.textMuted);
    const QRectF tr2(textLeft, r.center().y(), r.right() - textLeft - 6, r.height() / 2 - 6);
    p.drawText(tr2, Qt::AlignLeft | Qt::AlignVCenter,
               QFontMetrics(f).elidedText(subtitle, Qt::ElideRight, static_cast<int>(tr2.width())));
  };
  drawNode(QString::fromLatin1(kOrchestratorId), tr("Orchestrator"), tr("project chat"), tokens_.accent, true);
  for (const auto& a : agents_) {
    drawNode(a.id, a.name,
             stateText(a.state) + (a.taskTitle.isEmpty() ? QString() : QStringLiteral(" · ") + a.taskTitle),
             stateColor(a.state, tokens_), false);
  }
}

void AgentGraphView::mousePressEvent(QMouseEvent* event) {
  pressPos_ = event->position();
  pressPan_ = pan_;
  dragging_ = false;
  event->accept();
}

void AgentGraphView::mouseMoveEvent(QMouseEvent* event) {
  if (!(event->buttons() & Qt::LeftButton)) return;
  const QPointF d = event->position() - pressPos_;
  if (!dragging_ && std::hypot(d.x(), d.y()) < 4) return;
  dragging_ = true;
  userMoved_ = true;
  pan_ = pressPan_ + d;
  update();
}

void AgentGraphView::mouseReleaseEvent(QMouseEvent* event) {
  if (!dragging_ && event->button() == Qt::LeftButton) {
    const QString id = agentAt(event->position());
    if (!id.isEmpty()) {
      const QString agent = id == QLatin1String(kOrchestratorId) ? QString() : id;
      setSelected(id);
      emit agentActivated(agent);
    }
  }
  dragging_ = false;
}

void AgentGraphView::mouseDoubleClickEvent(QMouseEvent* event) {
  if (agentAt(event->position()).isEmpty()) fit();
}

void AgentGraphView::wheelEvent(QWheelEvent* event) {
  const double factor = std::pow(1.0015, event->angleDelta().y());
  const double next = std::clamp(zoom_ * factor, 0.3, 3.0);
  const QPointF anchor = event->position();
  const QPointF scene = toScene(anchor);
  zoom_ = next;
  pan_ = anchor - scene * zoom_;  // zoom around the cursor
  userMoved_ = true;
  update();
  event->accept();
}

void AgentGraphView::keyPressEvent(QKeyEvent* event) {
  switch (event->key()) {
    case Qt::Key_0:
      fit();
      return;
    case Qt::Key_Plus:
    case Qt::Key_Equal:
      zoom_ = std::min(zoom_ * 1.2, 3.0);
      userMoved_ = true;
      update();
      return;
    case Qt::Key_Minus:
      zoom_ = std::max(zoom_ / 1.2, 0.3);
      userMoved_ = true;
      update();
      return;
    default:
      QWidget::keyPressEvent(event);
  }
}

void AgentGraphView::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  if (!userMoved_) fit();
}

// ---- AgentListModel ----

void AgentListModel::setAgents(std::vector<AgentInfo> agents, qint64 nowUs) {
  beginResetModel();
  agents_ = std::move(agents);
  nowUs_ = nowUs;
  endResetModel();
}

int AgentListModel::rowCount(const QModelIndex& parent) const {
  return parent.isValid() ? 0 : static_cast<int>(agents_.size());
}

int AgentListModel::columnCount(const QModelIndex& parent) const {
  return parent.isValid() ? 0 : ColumnCount;
}

QVariant AgentListModel::data(const QModelIndex& index, int role) const {
  if (!index.isValid() || index.row() >= rowCount()) return {};
  const auto& a = agents_[static_cast<std::size_t>(index.row())];
  if (role == Qt::UserRole) return a.id;
  if (role == Qt::ForegroundRole && index.column() == State) return stateColor(a.state, tokensFor(false));
  if (role != Qt::DisplayRole && role != Qt::AccessibleTextRole) return {};
  switch (index.column()) {
    case Name:
      return a.name;
    case Role:
      return a.role;
    case State:
      return QStringLiteral("● ") + stateText(a.state);  // colour plus text, never colour alone
    case Task:
      return a.taskTitle;
    case Duration:
      return duration(core::agents::isTerminal(a.state) ? a.usage.wallMs : (nowUs_ - a.createdUs) / 1000);
    case Parent:
      return a.parentName.isEmpty() ? tr("Orchestrator") : a.parentName;
    default:
      return {};
  }
}

QVariant AgentListModel::headerData(int section, Qt::Orientation o, int role) const {
  if (o != Qt::Horizontal || role != Qt::DisplayRole) return {};
  switch (section) {
    case Name:
      return tr("Name");
    case Role:
      return tr("Role");
    case State:
      return tr("State");
    case Task:
      return tr("Task");
    case Duration:
      return tr("Duration");
    case Parent:
      return tr("Parent");
    default:
      return {};
  }
}

int AgentListModel::rowOf(const QString& agentId) const {
  for (std::size_t i = 0; i < agents_.size(); ++i) {
    if (agents_[i].id == agentId) return static_cast<int>(i);
  }
  return -1;
}

// ---- AgentsPage ----

AgentsPage::AgentsPage(QWidget* parent)
    : QWidget(parent), graph_(new AgentGraphView(this)), list_(new QTableView(this)), model_(new AgentListModel(this)) {
  setObjectName(QStringLiteral("AgentsPage"));
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  auto* split = new QSplitter(Qt::Vertical, this);
  split->addWidget(graph_);
  list_->setObjectName(QStringLiteral("AgentList"));
  list_->setAccessibleName(tr("Agents"));
  list_->setModel(model_);
  list_->setSelectionBehavior(QAbstractItemView::SelectRows);
  list_->setSelectionMode(QAbstractItemView::SingleSelection);
  list_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  list_->verticalHeader()->hide();
  list_->horizontalHeader()->setStretchLastSection(true);
  split->addWidget(list_);
  split->setStretchFactor(0, 3);
  split->setStretchFactor(1, 2);
  layout->addWidget(split);
  connect(graph_, &AgentGraphView::agentActivated, this, &AgentsPage::agentActivated);
  connect(list_, &QTableView::activated, this,
          [this](const QModelIndex& i) { emit agentActivated(i.data(Qt::UserRole).toString()); });
  connect(list_, &QTableView::clicked, this,
          [this](const QModelIndex& i) { emit agentActivated(i.data(Qt::UserRole).toString()); });
}

// ---- TaskTableModel ----

void TaskTableModel::setTasks(std::vector<TaskInfo> tasks, qint64 nowUs) {
  beginResetModel();
  tasks_ = std::move(tasks);
  nowUs_ = nowUs;
  endResetModel();
}

int TaskTableModel::rowCount(const QModelIndex& parent) const {
  return parent.isValid() ? 0 : static_cast<int>(tasks_.size());
}

int TaskTableModel::columnCount(const QModelIndex& parent) const {
  return parent.isValid() ? 0 : ColumnCount;
}

QVariant TaskTableModel::data(const QModelIndex& index, int role) const {
  if (!index.isValid() || index.row() >= rowCount()) return {};
  const auto& info = tasks_[static_cast<std::size_t>(index.row())];
  const auto& t = info.task;
  if (role == Qt::UserRole) return q(t.id);
  if (role != Qt::DisplayRole && role != Qt::AccessibleTextRole) return {};
  switch (index.column()) {
    case Title:
      return q(t.title);
    case Priority:
      return QStringLiteral("P%1").arg(t.priority);
    case Assignee:
      return info.assigneeName;
    case Dependencies:
      return info.blockedBy > 0    ? tr("blocked: %1").arg(info.blockedBy)
             : t.dependsOn.empty() ? QString()
                                   : tr("%n dependencies", nullptr, int(t.dependsOn.size()));
    case Status:
      return statusText(t.status);
    case Time:
      return duration(((core::agents::isFinished(t.status) ? t.updatedUs : nowUs_) - t.createdUs) / 1000);
    case Attempts:
      return QStringLiteral("%1/%2").arg(t.attempts).arg(t.maxAttempts);
    default:
      return {};
  }
}

QVariant TaskTableModel::headerData(int section, Qt::Orientation o, int role) const {
  if (o != Qt::Horizontal || role != Qt::DisplayRole) return {};
  switch (section) {
    case Title:
      return tr("Task");
    case Priority:
      return tr("Priority");
    case Assignee:
      return tr("Agent");
    case Dependencies:
      return tr("Dependencies");
    case Status:
      return tr("Status");
    case Time:
      return tr("Time");
    case Attempts:
      return tr("Attempts");
    default:
      return {};
  }
}

// ---- TaskBoardView ----

QString TaskBoardView::cardText(const TaskInfo& info, qint64 nowUs) {
  const auto& t = info.task;
  QStringList details;
  details << (info.assigneeName.isEmpty() ? QObject::tr("unassigned") : info.assigneeName);
  if (info.blockedBy > 0) details << QObject::tr("blocked: %1").arg(info.blockedBy);
  details << QObject::tr("attempts %1/%2").arg(t.attempts).arg(t.maxAttempts);
  details << duration(((core::agents::isFinished(t.status) ? t.updatedUs : nowUs) - t.createdUs) / 1000);
  return QStringLiteral("P%1 · %2\n%3").arg(t.priority).arg(q(t.title), details.join(QStringLiteral(" · ")));
}

TaskBoardView::TaskBoardView(QWidget* parent)
    : QWidget(parent),
      kanbanToggle_(new QPushButton(tr("Kanban"), this)),
      listToggle_(new QPushButton(tr("List"), this)),
      stack_(new QStackedWidget(this)),
      table_(new QTableView(this)),
      model_(new TaskTableModel(this)),
      cancel_(new QPushButton(tr("Cancel task"), this)),
      retry_(new QPushButton(tr("Run again…"), this)),
      agent_(new QPushButton(tr("Show agent"), this)) {
  setObjectName(QStringLiteral("TaskBoard"));
  auto* layout = new QVBoxLayout(this);
  auto* bar = new QHBoxLayout;
  for (auto* b : {kanbanToggle_, listToggle_}) {
    b->setCheckable(true);
    bar->addWidget(b);
  }
  kanbanToggle_->setChecked(true);
  bar->addStretch();
  cancel_->setObjectName(QStringLiteral("CancelTask"));
  retry_->setObjectName(QStringLiteral("RetryTask"));
  for (auto* b : {agent_, retry_, cancel_}) bar->addWidget(b);
  layout->addLayout(bar);

  auto* kanban = new QWidget(stack_);
  auto* cols = new QHBoxLayout(kanban);
  cols->setContentsMargins(0, 0, 0, 0);
  for (const auto s : kBoardColumns) {
    auto* col = new QWidget(kanban);
    auto* v = new QVBoxLayout(col);
    v->setContentsMargins(0, 0, 0, 0);
    auto* title = new QLabel(QStringLiteral("<b>%1</b>").arg(statusText(s)), col);
    v->addWidget(title);
    auto* list = new QListWidget(col);
    list->setObjectName(QStringLiteral("Column_") + q(std::string(core::agents::toString(s))));
    list->setAccessibleName(tr("%1 tasks").arg(statusText(s)));
    list->setWordWrap(true);
    list->setMinimumWidth(130);
    v->addWidget(list, 1);
    cols->addWidget(col);
    columns_[s] = list;
    connect(list, &QListWidget::itemClicked, this,
            [this](QListWidgetItem* item) { selectTask(item->data(Qt::UserRole).toString()); });
    connect(list, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* item) {
      if (item != nullptr) selectTask(item->data(Qt::UserRole).toString());
    });
  }
  auto* scroll = new QScrollArea(stack_);
  scroll->setWidget(kanban);
  scroll->setWidgetResizable(true);
  stack_->addWidget(scroll);

  table_->setObjectName(QStringLiteral("TaskList"));
  table_->setAccessibleName(tr("Tasks"));
  table_->setModel(model_);
  table_->setSelectionBehavior(QAbstractItemView::SelectRows);
  table_->setSelectionMode(QAbstractItemView::SingleSelection);
  table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table_->verticalHeader()->hide();
  table_->horizontalHeader()->setStretchLastSection(true);
  stack_->addWidget(table_);
  layout->addWidget(stack_, 1);
  connect(table_, &QTableView::clicked, this,
          [this](const QModelIndex& i) { selectTask(i.data(Qt::UserRole).toString()); });

  connect(kanbanToggle_, &QPushButton::clicked, this, [this] { setKanban(true); });
  connect(listToggle_, &QPushButton::clicked, this, [this] { setKanban(false); });
  connect(cancel_, &QPushButton::clicked, this, [this] {
    if (!selected_.isEmpty()) emit cancelRequested(selected_);
  });
  connect(retry_, &QPushButton::clicked, this, [this] {
    if (!selected_.isEmpty()) emit retryRequested(selected_);
  });
  connect(agent_, &QPushButton::clicked, this, [this] {
    for (const auto& t : model_->tasks()) {
      if (q(t.task.id) == selected_ && !t.task.assignee.empty()) emit agentRequested(q(t.task.assignee));
    }
  });
  updateButtons();
}

void TaskBoardView::setKanban(bool kanban) {
  stack_->setCurrentIndex(kanban ? 0 : 1);
  kanbanToggle_->setChecked(kanban);
  listToggle_->setChecked(!kanban);
}

bool TaskBoardView::isKanban() const {
  return stack_->currentIndex() == 0;
}

QListWidget* TaskBoardView::column(TaskStatus s) const {
  const auto it = columns_.find(s);
  return it == columns_.end() ? nullptr : it->second;
}

void TaskBoardView::setTasks(std::vector<TaskInfo> tasks, qint64 nowUs) {
  const DesignTokens t = tokensFor(false);
  for (auto& [s, list] : columns_) {
    const QSignalBlocker block(list);
    list->clear();
  }
  // Highest priority first inside a column, then creation order.
  std::vector<const TaskInfo*> sorted;
  for (const auto& info : tasks) sorted.push_back(&info);
  std::stable_sort(sorted.begin(), sorted.end(),
                   [](const TaskInfo* a, const TaskInfo* b) { return a->task.priority < b->task.priority; });
  for (const auto* info : sorted) {
    auto* list = column(info->task.status);
    if (list == nullptr) continue;
    const QSignalBlocker block(list);
    auto* item = new QListWidgetItem(cardText(*info, nowUs), list);
    item->setData(Qt::UserRole, q(info->task.id));
    item->setForeground(statusColor(info->task.status, t));
    item->setToolTip(q(info->task.description));
    if (q(info->task.id) == selected_) list->setCurrentItem(item);
  }
  model_->setTasks(std::move(tasks), nowUs);
  updateButtons();
}

void TaskBoardView::selectTask(const QString& taskId) {
  if (selected_ == taskId) return;
  selected_ = taskId;
  for (auto& [s, list] : columns_) {
    const QSignalBlocker block(list);
    for (int i = 0; i < list->count(); ++i) {
      if (list->item(i)->data(Qt::UserRole).toString() == taskId) list->setCurrentRow(i);
    }
  }
  updateButtons();
  emit taskSelected(taskId);
}

void TaskBoardView::updateButtons() {
  const TaskInfo* sel = nullptr;
  for (const auto& t : model_->tasks()) {
    if (q(t.task.id) == selected_) sel = &t;
  }
  const bool finished = sel != nullptr && core::agents::isFinished(sel->task.status);
  cancel_->setEnabled(sel != nullptr && !finished);
  retry_->setEnabled(sel != nullptr &&
                     (sel->task.status == TaskStatus::Failed || sel->task.status == TaskStatus::Cancelled ||
                      sel->task.status == TaskStatus::Blocked || sel->task.status == TaskStatus::Paused));
  agent_->setEnabled(sel != nullptr && !sel->task.assignee.empty());
}

// ---- AgentDetailPanel ----

AgentDetailPanel::AgentDetailPanel(QWidget* parent)
    : QWidget(parent),
      title_(wrapLabel(this)),
      state_(wrapLabel(this)),
      goal_(wrapLabel(this)),
      permissions_(wrapLabel(this)),
      tools_(wrapLabel(this)),
      error_(wrapLabel(this)),
      prompt_(monoBox(this)),
      outputs_(monoBox(this)),
      history_(new QListWidget(this)),
      body_(new QWidget(this)),
      empty_(new QLabel(tr("Select an agent in the graph or the list to see its details."), this)) {
  setObjectName(QStringLiteral("AgentDetail"));
  auto* outer = new QVBoxLayout(this);
  empty_->setAlignment(Qt::AlignCenter);
  empty_->setWordWrap(true);
  empty_->setEnabled(false);
  outer->addWidget(empty_);
  outer->addWidget(body_, 1);

  auto* layout = new QVBoxLayout(body_);
  layout->setContentsMargins(0, 0, 0, 0);
  QFont f = title_->font();
  f.setPointSizeF(f.pointSizeF() * 1.2);
  f.setBold(true);
  title_->setFont(f);
  layout->addWidget(title_);
  state_->setObjectName(QStringLiteral("AgentState"));
  layout->addWidget(state_);
  error_->setObjectName(QStringLiteral("AgentError"));
  layout->addWidget(error_);

  auto* controls = new QHBoxLayout;
  const auto addButton = [&](const QString& key, const QString& text) {
    auto* b = new QPushButton(text, body_);
    b->setObjectName(QStringLiteral("Agent_") + key);
    buttons_[key] = b;
    controls->addWidget(b);
    return b;
  };
  connect(addButton(QStringLiteral("pause"), tr("Pause")), &QPushButton::clicked, this,
          [this] { emit pauseRequested(id_); });
  connect(addButton(QStringLiteral("resume"), tr("Resume")), &QPushButton::clicked, this,
          [this] { emit resumeRequested(id_); });
  connect(addButton(QStringLiteral("cancel"), tr("Cancel")), &QPushButton::clicked, this,
          [this] { emit cancelRequested(id_); });
  connect(addButton(QStringLiteral("retry"), tr("Run again…")), &QPushButton::clicked, this,
          [this] { emit retryRequested(taskId_); });
  auto* kill = addButton(QStringLiteral("kill"), QStringLiteral("⛔ ") + tr("Kill"));
  kill->setToolTip(tr("Stops this agent and its subagents now, including their processes"));
  connect(kill, &QPushButton::clicked, this, [this] { emit killRequested(id_); });
  layout->addLayout(controls);
  auto* links = new QHBoxLayout;
  auto* handoff = new QPushButton(tr("Show handoff prompt"), body_);
  buttons_[QStringLiteral("handoff")] = handoff;
  connect(handoff, &QPushButton::clicked, this, [this] { emit handoffRequested(id_); });
  auto* timeline = new QPushButton(tr("Show its timeline"), body_);
  buttons_[QStringLiteral("timeline")] = timeline;
  connect(timeline, &QPushButton::clicked, this, [this] { emit timelineRequested(id_); });
  links->addWidget(handoff);
  links->addWidget(timeline);
  links->addStretch();
  layout->addLayout(links);

  auto* tabs = new QTabWidget(body_);
  // Overview: goal, tools, permissions, usage.
  auto* overview = new QWidget(tabs);
  auto* form = new QFormLayout(overview);
  form->addRow(tr("Goal:"), goal_);
  form->addRow(tr("Tools, skills, MCP:"), tools_);
  permissions_->setObjectName(QStringLiteral("AgentPermissions"));
  form->addRow(tr("Permissions:"), permissions_);
  for (const auto& [key, label] :
       std::vector<std::pair<QString, QString>>{{QStringLiteral("tokens"), tr("Tokens:")},
                                                {QStringLiteral("tool_calls"), tr("Tool calls:")},
                                                {QStringLiteral("time"), tr("Time:")},
                                                {QStringLiteral("output"), tr("Output:")}}) {
    auto* bar = new QProgressBar(overview);
    bar->setObjectName(QStringLiteral("Budget_") + key);
    bar->setTextVisible(true);
    bars_[key] = bar;
    form->addRow(label, bar);
  }
  tabs->addTab(overview, tr("Overview"));
  // Prompt: the full system prompt and the instructions it received, read-only, with copy.
  auto* promptPage = new QWidget(tabs);
  auto* pv = new QVBoxLayout(promptPage);
  prompt_->setObjectName(QStringLiteral("AgentPrompt"));
  prompt_->setAccessibleName(tr("System prompt and instructions"));
  pv->addWidget(prompt_, 1);
  auto* copy = new QPushButton(tr("Copy"), promptPage);
  buttons_[QStringLiteral("copy")] = copy;
  connect(copy, &QPushButton::clicked, this, [this] { QApplication::clipboard()->setText(prompt_->toPlainText()); });
  pv->addWidget(copy, 0, Qt::AlignRight);
  tabs->addTab(promptPage, tr("Prompt"));
  history_->setObjectName(QStringLiteral("AgentHistory"));
  history_->setAccessibleName(tr("State history"));
  tabs->addTab(history_, tr("States"));
  outputs_->setObjectName(QStringLiteral("AgentOutputs"));
  tabs->addTab(outputs_, tr("Outputs"));
  layout->addWidget(tabs, 1);
  setAgent(std::nullopt);
}

QProgressBar* AgentDetailPanel::bar(const QString& dimension) const {
  const auto it = bars_.find(dimension);
  return it == bars_.end() ? nullptr : it->second;
}

QPushButton* AgentDetailPanel::button(const QString& action) const {
  const auto it = buttons_.find(action);
  return it == buttons_.end() ? nullptr : it->second;
}

void AgentDetailPanel::setAgent(const std::optional<AgentInfo>& agent) {
  empty_->setVisible(!agent);
  body_->setVisible(agent.has_value());
  if (!agent) {
    id_.clear();
    taskId_.clear();
    return;
  }
  const auto& a = *agent;
  const bool changed = id_ != a.id;
  id_ = a.id;
  taskId_ = a.taskId;
  title_->setText(a.name + (a.role.isEmpty() || a.role == a.name ? QString() : QStringLiteral(" – ") + a.role));
  state_->setText(QStringLiteral("<span style=\"color:%1\">●</span> %2%3%4")
                      .arg(stateColor(a.state, tokensFor(false)).name(), stateText(a.state).toHtmlEscaped(),
                           a.taskTitle.isEmpty() ? QString() : tr(" · task: %1").arg(a.taskTitle.toHtmlEscaped()),
                           a.model.isEmpty() ? QString() : tr(" · model: %1").arg(a.model.toHtmlEscaped())));
  error_->setVisible(!a.lastError.isEmpty());
  error_->setText(QStringLiteral("⚠ ") + a.lastError);
  goal_->setText(q(a.handoff.goal));
  tools_->setText(tr("Tools: %1\nSkills: %2\nMCP servers: %3")
                      .arg(joined(a.handoff.tools), joined(a.handoff.skills), joined(a.handoff.mcpServers)));
  // Effective permissions: what the handoff granted explicitly, always further limited by the project's policy
  // (inherited). Everything else is denied.
  QStringList risks;
  const auto perms = a.handoff.permissions.toJson();
  for (const auto& r : perms["risks"]) risks << q(r.get<std::string>());
  permissions_->setText(
      tr("Explicit (handoff from %1): %2\nFolders: %3\nInherited: the project's policy still applies and can "
         "only narrow these; anything else is denied.%4")
          .arg(q(a.handoff.fromAgent), risks.isEmpty() ? tr("none") : risks.join(QStringLiteral(", ")),
               a.handoff.permissions.roots.empty() ? tr("the project's folders") : joined(a.handoff.permissions.roots),
               a.tainted ? tr("\nTainted: it read untrusted content, so risky actions ask first.") : QString()));
  const auto setBar = [&](const QString& key, qint64 used, qint64 max, const QString& unit) {
    auto* b = bars_[key];
    b->setRange(0, 1000);
    b->setValue(max > 0 ? static_cast<int>(std::min<qint64>(1000, used * 1000 / max)) : 0);
    b->setFormat(QStringLiteral("%1 / %2 %3").arg(used).arg(max).arg(unit));
  };
  setBar(QStringLiteral("tokens"), a.usage.tokens, a.budget.maxTokens, tr("tokens"));
  setBar(QStringLiteral("tool_calls"), a.usage.toolCalls, a.budget.maxToolCalls, tr("calls"));
  setBar(QStringLiteral("time"), a.usage.wallMs / 1000, a.budget.maxWallMs / 1000, tr("s"));
  setBar(QStringLiteral("output"), a.usage.outputBytes, a.budget.maxOutputBytes, tr("bytes"));

  const QString prompt = tr("=== System prompt ===\n%1\n\n=== Instructions received ===\n%2")
                             .arg(a.systemPrompt, a.instructions.isEmpty() ? tr("(none yet)") : a.instructions);
  if (prompt_->toPlainText() != prompt) {
    const int scroll = changed ? 0 : prompt_->verticalScrollBar()->value();
    prompt_->setPlainText(prompt);
    prompt_->verticalScrollBar()->setValue(scroll);
  }
  history_->clear();
  for (const auto& h : a.history) {
    history_->addItem(QStringLiteral("%1  %2%3")
                          .arg(QDateTime::fromMSecsSinceEpoch(h.timeUs / 1000).toString(QStringLiteral("HH:mm:ss")),
                               stateText(h.state), h.reason.isEmpty() ? QString() : QStringLiteral(" – ") + h.reason));
  }
  outputs_->setPlainText(a.outputs.isEmpty() ? tr("(no output yet)") : a.outputs.join(QStringLiteral("\n\n---\n\n")));

  using S = AgentState;
  const S s = a.state;
  const bool terminal = core::agents::isTerminal(s);
  buttons_[QStringLiteral("pause")]->setEnabled(!terminal && s != S::Paused);
  buttons_[QStringLiteral("resume")]->setEnabled(s == S::Paused);
  buttons_[QStringLiteral("cancel")]->setEnabled(!terminal);
  buttons_[QStringLiteral("kill")]->setEnabled(!terminal);
  buttons_[QStringLiteral("retry")]->setEnabled(!a.taskId.isEmpty() && s != S::Running && s != S::Planning);
  buttons_[QStringLiteral("handoff")]->setEnabled(!a.handoff.role.empty());
}

// ---- HandoffInspectDialog ----

HandoffInspectDialog::HandoffInspectDialog(const core::agents::HandoffPrompt& prompt, QWidget* parent)
    : QDialog(parent) {
  setObjectName(QStringLiteral("HandoffInspectDialog"));
  setWindowTitle(tr("Handoff prompt – %1").arg(q(prompt.role)));
  setAttribute(Qt::WA_DeleteOnClose);
  resize(720, 560);
  auto* layout = new QVBoxLayout(this);
  const std::string text = prompt.render();
  auto* head = new QLabel(tr("From <b>%1</b> to <b>%2</b> · SHA-256 %3")
                              .arg(q(prompt.fromAgent).toHtmlEscaped(), q(prompt.toAgent).toHtmlEscaped(),
                                   q(core::agents::sha256Hex(text)).left(16)),
                          this);
  head->setTextInteractionFlags(Qt::TextSelectableByMouse);
  layout->addWidget(head);
  auto* tabs = new QTabWidget(this);
  rendered_ = monoBox(tabs);
  rendered_->setObjectName(QStringLiteral("HandoffText"));
  rendered_->setPlainText(q(text));
  tabs->addTab(rendered_, tr("Prompt"));
  diff_ = monoBox(tabs);
  diff_->setObjectName(QStringLiteral("HandoffDiff"));
  diff_->setPlainText(
      q(core::tools::unifiedDiff(core::agents::handoffTemplate(), text, "template", "handoff").unified));
  tabs->addTab(diff_, tr("Diff against the template"));
  auto* json = monoBox(tabs);
  json->setPlainText(q(prompt.toJson().dump(2)));
  tabs->addTab(json, tr("JSON"));
  layout->addWidget(tabs, 1);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  layout->addWidget(buttons);
}

// ---- RetryTaskDialog ----

RetryTaskDialog::RetryTaskDialog(const QString& title, const QString& inputJson, QWidget* parent)
    : QDialog(parent), editor_(monoBox(this)), error_(new QLabel(this)), ok_(nullptr) {
  setObjectName(QStringLiteral("RetryTaskDialog"));
  setWindowTitle(tr("Run the task again"));
  auto* layout = new QVBoxLayout(this);
  auto* intro = new QLabel(tr("Run <b>%1</b> again. You can change its input first.").arg(title.toHtmlEscaped()), this);
  intro->setWordWrap(true);
  layout->addWidget(intro);
  editor_->setReadOnly(false);
  editor_->setAccessibleName(tr("Task input (JSON)"));
  const auto doc = QJsonDocument::fromJson(inputJson.toUtf8());
  editor_->setPlainText(doc.isNull() ? inputJson : QString::fromUtf8(doc.toJson(QJsonDocument::Indented)));
  layout->addWidget(editor_, 1);
  error_->setStyleSheet(QStringLiteral("color: #c62828"));
  layout->addWidget(error_);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
  ok_ = buttons->button(QDialogButtonBox::Ok);
  ok_->setText(tr("Run again"));
  connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  layout->addWidget(buttons);
  const auto validate = [this] {
    QJsonParseError err{};
    QJsonDocument::fromJson(editor_->toPlainText().toUtf8(), &err);
    const bool ok = err.error == QJsonParseError::NoError;
    error_->setText(ok ? QString() : tr("Not valid JSON: %1").arg(err.errorString()));
    ok_->setEnabled(ok);
  };
  connect(editor_, &QPlainTextEdit::textChanged, this, validate);
  validate();
}

QString RetryTaskDialog::input() const {
  return editor_->toPlainText();
}

}  // namespace od::ui
