// M9: agent observability views and the mascot's states (spec 5.7, 5.9, 15.2, acceptance 33-34).
#include <set>

#include <QApplication>
#include <QImage>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSignalSpy>
#include <QStandardItemModel>
#include <QTableView>
#include <QTest>

#include "od/ui/activity/ActivityPanel.hpp"
#include "od/ui/agents/AgentViews.hpp"
#include "od/ui/mascot/Mascot.hpp"

using od::core::agents::AgentState;
using od::core::agents::TaskStatus;
using od::ui::AgentInfo;
using od::ui::EdgeKind;
using od::ui::MascotAnimator;
using od::ui::MascotInputs;
using od::ui::MascotState;

namespace {

const std::vector<MascotState> kStates = {MascotState::Idle,    MascotState::Listening,       MascotState::Thinking,
                                          MascotState::Working, MascotState::WaitingApproval, MascotState::Success,
                                          MascotState::Error,   MascotState::Offline};

QImage render(MascotState state, bool dark, int px = 96) {
  const auto t = od::ui::tokensFor(dark);
  QImage img(px, px, QImage::Format_ARGB32_Premultiplied);
  img.fill(Qt::transparent);
  QPainter p(&img);
  od::ui::paintMascot(p, QRectF(0, 0, px, px), od::ui::basePose(state, t), t);
  return img;
}

int differingPixels(const QImage& a, const QImage& b) {
  int n = 0;
  for (int y = 0; y < a.height(); ++y) {
    for (int x = 0; x < a.width(); ++x) {
      if (a.pixel(x, y) != b.pixel(x, y)) ++n;
    }
  }
  return n;
}

bool hasColorNear(const QImage& img, const QColor& c, int tolerance = 40) {
  for (int y = 0; y < img.height(); ++y) {
    for (int x = 0; x < img.width(); ++x) {
      const QColor p = QColor::fromRgba(img.pixel(x, y));
      if (p.alpha() > 200 && std::abs(p.red() - c.red()) < tolerance && std::abs(p.green() - c.green()) < tolerance &&
          std::abs(p.blue() - c.blue()) < tolerance) {
        return true;
      }
    }
  }
  return false;
}

double meanSaturation(const QImage& img) {
  double sum = 0;
  int n = 0;
  for (int y = 0; y < img.height(); ++y) {
    for (int x = 0; x < img.width(); ++x) {
      const QColor p = QColor::fromRgba(img.pixel(x, y));
      if (p.alpha() > 200) {
        sum += p.hslSaturationF();
        ++n;
      }
    }
  }
  return n > 0 ? sum / n : 0;
}

AgentInfo agent(const QString& id, const QString& name, AgentState s, const QString& parent = {}) {
  AgentInfo a;
  a.id = id;
  a.name = name;
  a.role = name;
  a.state = s;
  a.parentId = parent;
  a.handoff.role = name.toStdString();
  a.handoff.goal = "Goal of " + name.toStdString();
  a.handoff.fromAgent = "orchestrator";
  a.handoff.tools = {"fs.read"};
  a.handoff.permissions.risks = {od::core::tools::RiskClass::Read, od::core::tools::RiskClass::Write};
  a.budget.maxTokens = 1000;
  a.usage.tokens = 250;
  a.systemPrompt = QStringLiteral("SYSTEM PROMPT OF ") + name;
  a.instructions = QStringLiteral("Task t1: analyse");
  return a;
}

}  // namespace

class AgentViewsTest : public QObject {
  Q_OBJECT

 private slots:
  // --- Mascot (spec 15.2, acceptance 34) ---------------------------------------------------------------------
  void mascotSnapshotsForEveryState() {
    for (const bool dark : {false, true}) {
      std::vector<QImage> images;
      for (const auto s : kStates) {
        const QImage img = render(s, dark);
        QCOMPARE(img, render(s, dark));  // deterministic
        images.push_back(img);
      }
      // Every state is visibly its own pose.
      for (std::size_t i = 0; i < images.size(); ++i) {
        for (std::size_t j = i + 1; j < images.size(); ++j) {
          QVERIFY2(differingPixels(images[i], images[j]) > 20,
                   qPrintable(QStringLiteral("states %1 and %2 look the same").arg(i).arg(j)));
        }
      }
      const auto t = od::ui::tokensFor(dark);
      QVERIFY(hasColorNear(render(MascotState::Error, dark), t.danger));  // red antenna tip
      QVERIFY(meanSaturation(render(MascotState::Offline, dark)) < meanSaturation(render(MascotState::Idle, dark)));
      // The question bubble sits top right.
      const QImage waiting = render(MascotState::WaitingApproval, dark);
      QVERIFY(differingPixels(waiting.copy(64, 0, 32, 28), render(MascotState::Idle, dark).copy(64, 0, 32, 28)) > 50);
    }
  }

  void mascotAnimatesEachState() {
    MascotAnimator anim(7);
    // Thinking: the dots orbit with a 1.2 s period, the antenna pulses.
    anim.setState(MascotState::Thinking);
    const auto t0 = anim.poseAt(300);
    const auto t1 = anim.poseAt(600);
    QVERIFY(t0.orbitPhase >= 0 && t1.orbitPhase >= 0);
    QVERIFY(std::abs(t1.orbitPhase - t0.orbitPhase - 0.25) < 1e-9);
    QVERIFY(std::abs(anim.poseAt(1800).orbitPhase - 0.5) < 1e-9);
    // Working: sways within +-2 degrees, eyes narrowed.
    anim.setState(MascotState::Working);
    double maxTilt = 0;
    for (int ms = 2100; ms < 4000; ms += 50) maxTilt = std::max(maxTilt, std::abs(anim.poseAt(ms).tiltDeg));
    QVERIFY(maxTilt > 1.5 && maxTilt <= 2.0 + 1e-9);
    QVERIFY(std::abs(anim.poseAt(4000).eyeOpenness - 0.7) < 1e-9);
    // Waiting for approval: a hop in the first 400 ms of every 2 s.
    anim.setState(MascotState::WaitingApproval);  // starts at 4000
    QVERIFY(anim.poseAt(4200).offsetY < 0);
    QCOMPARE(anim.poseAt(5000).offsetY, 0.0);
    QVERIFY(anim.poseAt(6200).offsetY < 0);  // the next hop
    QCOMPARE(anim.poseAt(6200).bubble, od::ui::Bubble::Question);
    // Error: shakes for 300 ms, then stays still with crossed eyes.
    anim.setState(MascotState::Error);  // at 6200
    double shake = 0;
    for (int ms = 6210; ms < 6500; ms += 10) shake = std::max(shake, std::abs(anim.poseAt(ms).offsetX));
    QVERIFY(shake > 0.005 && shake <= 0.03);
    QCOMPARE(anim.poseAt(6600).offsetX, 0.0);
    QCOMPARE(anim.poseAt(6600).eyeShape, od::ui::EyeShape::Cross);
    // Success: one bounce, then back to idle by itself.
    QSignalSpy states(&anim, &MascotAnimator::stateChanged);
    anim.setState(MascotState::Success);  // at 6600
    QVERIFY(anim.poseAt(6850).offsetY < 0);
    QCOMPARE(anim.poseAt(7200).offsetY, 0.0);
    QCOMPARE(anim.state(), MascotState::Success);
    (void)anim.poseAt(8200);
    QCOMPARE(anim.state(), MascotState::Idle);
    QCOMPARE(states.count(), 2);
    QCOMPARE(states.last().at(0).value<MascotState>(), MascotState::Idle);
  }

  void mascotTransitionsBlendAndReducedMotionIsStill() {
    MascotAnimator anim(3);
    (void)anim.poseAt(1000);
    anim.setState(MascotState::Working);  // eyes 1.0 -> 0.7 over 200 ms
    const double mid = anim.poseAt(1100).eyeOpenness;
    QVERIFY(mid < 1.0 && mid > 0.7);
    QCOMPARE(anim.poseAt(1250).eyeOpenness, 0.7);
    const auto a = od::ui::basePose(MascotState::Idle, od::ui::tokensFor(false));
    const auto b = od::ui::basePose(MascotState::Error, od::ui::tokensFor(false));
    QCOMPARE(od::ui::mixPoses(a, b, 0.2).eyeShape, od::ui::EyeShape::Open);
    QCOMPARE(od::ui::mixPoses(a, b, 0.8).eyeShape, od::ui::EyeShape::Cross);

    MascotAnimator still(3);
    still.setReducedMotion(true);
    for (const auto s : kStates) {
      still.setState(s);
      const auto base = od::ui::basePose(s, od::ui::tokensFor(false));
      for (int ms : {10, 333, 1200, 2050}) {
        const auto p = still.poseAt(ms + 3000 * static_cast<int>(s));
        QCOMPARE(p.bodyScale, base.bodyScale);
        QCOMPARE(p.tiltDeg, 0.0);
        QCOMPARE(p.offsetX, 0.0);
        QCOMPARE(p.offsetY, 0.0);
      }
    }
  }

  void mascotStateFollowsTheApp() {
    MascotInputs in;
    QVERIFY(od::ui::mascotStateFor(in) == MascotState::Idle);
    in.typing = true;
    QVERIFY(od::ui::mascotStateFor(in) == MascotState::Listening);
    in.generating = true;
    QVERIFY(od::ui::mascotStateFor(in) == MascotState::Thinking);
    in.agentsRunning = 2;
    QVERIFY(od::ui::mascotStateFor(in) == MascotState::Working);
    in.error = true;
    QVERIFY(od::ui::mascotStateFor(in) == MascotState::Error);
    in.pendingApprovals = 1;
    QVERIFY(od::ui::mascotStateFor(in) == MascotState::WaitingApproval);
    in.offline = true;
    QVERIFY(od::ui::mascotStateFor(in) == MascotState::Offline);
    MascotInputs done;
    done.succeeded = true;
    QVERIFY(od::ui::mascotStateFor(done) == MascotState::Success);
    QVERIFY(od::ui::orchestratorState({agent("a", "A", AgentState::Running)}, false) == MascotState::Working);
    QVERIFY(od::ui::orchestratorState({agent("a", "A", AgentState::NeedsApproval)}, false) ==
            MascotState::WaitingApproval);
  }

  // --- Agent graph (spec 5.9.2) ------------------------------------------------------------------------------
  void layeredLayoutPutsChildrenUnderParents() {
    const QStringList nodes{"orchestrator", "a", "b", "c", "d"};
    const std::vector<od::ui::GraphEdge> edges{{"orchestrator", "a", EdgeKind::Handoff},
                                               {"orchestrator", "b", EdgeKind::Spawn},
                                               {"b", "c", EdgeKind::Handoff},
                                               {"a", "d", EdgeKind::Spawn},
                                               {"c", "a", EdgeKind::Message},  // messages do not change layers
                                               {"d", "a", EdgeKind::Spawn}};   // a cycle must not hang
    const auto pos = od::ui::layeredLayout(nodes, edges, QSizeF(100, 50));
    QCOMPARE(pos.at("orchestrator").y(), 0.0);
    QCOMPARE(pos.at("a").y(), 50.0);
    QCOMPARE(pos.at("b").y(), 50.0);
    QCOMPARE(pos.at("c").y(), 100.0);
    QCOMPARE(pos.at("d").y(), 100.0);
    QVERIFY(pos.at("a").x() < pos.at("b").x());
    QVERIFY(pos.at("d").x() < pos.at("c").x());  // barycentre: d under a, c under b
    std::set<std::pair<double, double>> unique;
    for (const auto& [id, p] : pos) unique.insert({p.x(), p.y()});
    QCOMPARE(unique.size(), pos.size());  // no overlaps
  }

  void graphClickOpensTheAgentAndZoomPans() {
    od::ui::AgentGraphView view;
    view.resize(600, 400);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    view.setGraph({agent("a1", "Analyst", AgentState::Running), agent("a2", "Writer", AgentState::Done, "a1")},
                  {{"orchestrator", "a1", EdgeKind::Handoff},
                   {"a1", "a2", EdgeKind::Spawn},
                   {"a2", "orchestrator", EdgeKind::Message}},
                  MascotState::Working);
    QSignalSpy activated(&view, &od::ui::AgentGraphView::agentActivated);
    const auto center = view.nodeCenter(QStringLiteral("a2"));
    QVERIFY(center.has_value());
    QTest::mouseClick(&view, Qt::LeftButton, {}, center->toPoint());
    QCOMPARE(activated.count(), 1);
    QCOMPARE(activated.at(0).at(0).toString(), QStringLiteral("a2"));
    QTest::mouseClick(&view, Qt::LeftButton, {}, view.nodeCenter({})->toPoint());
    QCOMPARE(activated.last().at(0).toString(), QString());  // the orchestrator
    QCOMPARE(view.agentAt(QPointF(2, 2)), QString());

    const double before = view.zoom();
    QTest::keyClick(&view, Qt::Key_Plus);
    QVERIFY(view.zoom() > before);
    // Drag pans: the node follows the mouse.
    const QPoint start = view.nodeCenter(QStringLiteral("a1"))->toPoint() + QPoint(0, 60);
    QTest::mousePress(&view, Qt::LeftButton, {}, start);
    QMouseEvent move(QEvent::MouseMove, QPointF(start + QPoint(40, 0)),
                     view.mapToGlobal(QPointF(start + QPoint(40, 0))), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    const QPointF beforeDrag = *view.nodeCenter(QStringLiteral("a1"));
    QApplication::sendEvent(&view, &move);
    QTest::mouseRelease(&view, Qt::LeftButton, {}, start + QPoint(40, 0));
    QVERIFY(std::abs(view.nodeCenter(QStringLiteral("a1"))->x() - beforeDrag.x() - 40) < 1);
    QCOMPARE(activated.count(), 2);  // a drag is not a click
    QTest::keyClick(&view, Qt::Key_0);
    QVERIFY(view.zoom() <= 1.5);
  }

  void agentListShowsStateTaskAndParent() {
    od::ui::AgentListModel model;
    auto a = agent("a1", "Analyst", AgentState::Running);
    a.taskTitle = QStringLiteral("Analyse data");
    a.createdUs = 1'000'000;
    model.setAgents({a, agent("a2", "Writer", AgentState::Error, "a1")}, 66'000'000);
    QCOMPARE(model.rowCount(), 2);
    QVERIFY(model.index(0, od::ui::AgentListModel::State).data().toString().contains(QStringLiteral("running")));
    QCOMPARE(model.index(0, od::ui::AgentListModel::Task).data().toString(), QStringLiteral("Analyse data"));
    QCOMPARE(model.index(0, od::ui::AgentListModel::Duration).data().toString(), QStringLiteral("1 min 5 s"));
    QCOMPARE(model.index(0, od::ui::AgentListModel::Parent).data().toString(), QStringLiteral("Orchestrator"));
    QCOMPARE(model.rowOf(QStringLiteral("a2")), 1);
  }

  // --- Task board (spec 5.9.3) -------------------------------------------------------------------------------
  void taskBoardKanbanAndListWithControls() {
    od::ui::TaskBoardView board;
    std::vector<od::ui::TaskInfo> tasks;
    for (const auto& [id, status, prio] :
         std::vector<std::tuple<const char*, TaskStatus, int>>{{"t1", TaskStatus::Done, 1},
                                                               {"t2", TaskStatus::Running, 0},
                                                               {"t3", TaskStatus::Pending, 2},
                                                               {"t4", TaskStatus::Failed, 1}}) {
      od::ui::TaskInfo info;
      info.task.id = id;
      info.task.title = std::string("Task ") + id;
      info.task.status = status;
      info.task.priority = prio;
      info.task.attempts = 1;
      info.task.maxAttempts = 3;
      info.task.createdUs = 0;
      info.task.updatedUs = 4'000'000;
      if (std::string(id) == "t3") {
        info.task.dependsOn = {"t2", "t4"};
        info.blockedBy = 2;
      }
      if (std::string(id) == "t2") {
        info.task.assignee = "a1";
        info.assigneeName = QStringLiteral("Analyst");
      }
      tasks.push_back(info);
    }
    board.setTasks(tasks, 10'000'000);
    QVERIFY(board.isKanban());
    QCOMPARE(board.column(TaskStatus::Done)->count(), 1);
    QCOMPARE(board.column(TaskStatus::Running)->count(), 1);
    const QString pending = board.column(TaskStatus::Pending)->item(0)->text();
    QVERIFY(pending.startsWith(QStringLiteral("P2 · Task t3")));
    QVERIFY(pending.contains(QStringLiteral("blocked: 2")));
    QVERIFY(pending.contains(QStringLiteral("attempts 1/3")));
    QVERIFY(board.column(TaskStatus::Running)->item(0)->text().contains(QStringLiteral("Analyst")));

    QVERIFY(!board.cancelButton()->isEnabled());
    QSignalSpy retry(&board, &od::ui::TaskBoardView::retryRequested);
    QSignalSpy cancel(&board, &od::ui::TaskBoardView::cancelRequested);
    QSignalSpy agentReq(&board, &od::ui::TaskBoardView::agentRequested);
    board.selectTask(QStringLiteral("t4"));
    QVERIFY(board.retryButton()->isEnabled());
    QVERIFY(!board.cancelButton()->isEnabled());  // already finished
    board.retryButton()->click();
    QCOMPARE(retry.count(), 1);
    QCOMPARE(retry.at(0).at(0).toString(), QStringLiteral("t4"));
    board.selectTask(QStringLiteral("t2"));
    QVERIFY(board.cancelButton()->isEnabled());
    QVERIFY(!board.retryButton()->isEnabled());
    board.cancelButton()->click();
    QCOMPARE(cancel.at(0).at(0).toString(), QStringLiteral("t2"));
    for (auto* b : board.findChildren<QPushButton*>()) {
      if (b->text() == QStringLiteral("Show agent")) b->click();
    }
    QCOMPARE(agentReq.at(0).at(0).toString(), QStringLiteral("a1"));

    board.setKanban(false);
    QVERIFY(!board.isKanban());
    auto* model = board.table()->model();
    QCOMPARE(model->rowCount(), 4);
    QCOMPARE(model->index(2, od::ui::TaskTableModel::Dependencies).data().toString(), QStringLiteral("blocked: 2"));
    QCOMPARE(model->index(2, od::ui::TaskTableModel::Priority).data().toString(), QStringLiteral("P2"));
    QCOMPARE(model->index(0, od::ui::TaskTableModel::Time).data().toString(), QStringLiteral("4 s"));
    QCOMPARE(model->index(3, od::ui::TaskTableModel::Attempts).data().toString(), QStringLiteral("1/3"));
  }

  // --- Agent detail (spec 5.9.4/5) ---------------------------------------------------------------------------
  void agentDetailShowsPromptPermissionsAndControls() {
    od::ui::AgentDetailPanel panel;
    QVERIFY(panel.agentId().isEmpty());
    auto a = agent("a1", "Analyst", AgentState::Running);
    a.taskId = QStringLiteral("t1");
    a.history = {{AgentState::Idle, QStringLiteral("created by orchestrator"), 1'000'000},
                 {AgentState::Running, QStringLiteral("task Analyse"), 2'000'000}};
    a.lastError = QString();
    panel.setAgent(a);
    QCOMPARE(panel.agentId(), QStringLiteral("a1"));
    QVERIFY(panel.promptView()->isReadOnly());
    QVERIFY(panel.promptView()->toPlainText().contains(QStringLiteral("SYSTEM PROMPT OF Analyst")));
    QVERIFY(panel.promptView()->toPlainText().contains(QStringLiteral("Task t1: analyse")));
    QVERIFY(panel.permissionsLabel()->text().contains(QStringLiteral("Explicit (handoff from orchestrator)")));
    QVERIFY(panel.permissionsLabel()->text().contains(QStringLiteral("write")));
    QVERIFY(panel.permissionsLabel()->text().contains(QStringLiteral("Inherited")));
    QCOMPARE(panel.historyList()->count(), 2);
    QCOMPARE(panel.bar(QStringLiteral("tokens"))->value(), 250);
    QVERIFY(panel.bar(QStringLiteral("tokens"))->text().contains(QStringLiteral("250 / 1000")));
    QVERIFY(panel.button(QStringLiteral("pause"))->isEnabled());
    QVERIFY(!panel.button(QStringLiteral("resume"))->isEnabled());
    QVERIFY(!panel.button(QStringLiteral("retry"))->isEnabled());  // running
    QVERIFY(panel.button(QStringLiteral("kill"))->isEnabled());

    QSignalSpy pause(&panel, &od::ui::AgentDetailPanel::pauseRequested);
    QSignalSpy kill(&panel, &od::ui::AgentDetailPanel::killRequested);
    QSignalSpy handoff(&panel, &od::ui::AgentDetailPanel::handoffRequested);
    QSignalSpy timeline(&panel, &od::ui::AgentDetailPanel::timelineRequested);
    panel.button(QStringLiteral("pause"))->click();
    panel.button(QStringLiteral("kill"))->click();
    panel.button(QStringLiteral("handoff"))->click();
    panel.button(QStringLiteral("timeline"))->click();
    QCOMPARE(pause.at(0).at(0).toString(), QStringLiteral("a1"));
    QCOMPARE(kill.count(), 1);
    QCOMPARE(handoff.count(), 1);
    QCOMPARE(timeline.count(), 1);

    a.state = AgentState::Paused;
    a.lastError = QStringLiteral("budget exhausted: tokens");
    panel.setAgent(a);
    QVERIFY(panel.button(QStringLiteral("resume"))->isEnabled());
    QVERIFY(!panel.button(QStringLiteral("pause"))->isEnabled());
    QSignalSpy retry(&panel, &od::ui::AgentDetailPanel::retryRequested);
    panel.button(QStringLiteral("retry"))->click();
    QCOMPARE(retry.at(0).at(0).toString(), QStringLiteral("t1"));
    QVERIFY(panel.findChild<QLabel*>(QStringLiteral("AgentError"))->text().contains(QStringLiteral("budget")));
    a.state = AgentState::Done;
    panel.setAgent(a);
    QVERIFY(!panel.button(QStringLiteral("kill"))->isEnabled());
    QVERIFY(!panel.button(QStringLiteral("cancel"))->isEnabled());
    panel.setAgent(std::nullopt);
    QVERIFY(panel.agentId().isEmpty());
  }

  void handoffInspectorDiffsAgainstTheTemplate() {
    od::core::agents::HandoffPrompt h;
    h.id = "h1";
    h.fromAgent = "orchestrator";
    h.role = "Analyst";
    h.goal = "Find the trend in data/q4.csv";
    h.expectedOutput.doneCriteria = "a table";
    h.tools = {"fs.read"};
    h.permissions.risks = {od::core::tools::RiskClass::Read};
    od::ui::HandoffInspectDialog dialog(h);
    QVERIFY(dialog.rendered()->isReadOnly());
    QVERIFY(dialog.rendered()->toPlainText().contains(QStringLiteral("Find the trend")));
    const QString diff = dialog.diff()->toPlainText();
    QVERIFY(diff.contains(QStringLiteral("+Find the trend in data/q4.csv")));
    QVERIFY(diff.contains(QStringLiteral("-<goal>")));
    QVERIFY(!diff.contains(QStringLiteral("-## Security rules")));  // the fixed text matches the template
  }

  void retryDialogNeedsValidJson() {
    od::ui::RetryTaskDialog dialog(QStringLiteral("Task t4"), QStringLiteral("{\"n\":1}"));
    QVERIFY(dialog.okButton()->isEnabled());
    dialog.editor()->setPlainText(QStringLiteral("{\"n\": "));
    QVERIFY(!dialog.okButton()->isEnabled());
    dialog.editor()->setPlainText(QStringLiteral("{\"n\": 2}"));
    QVERIFY(dialog.okButton()->isEnabled());
    QCOMPARE(dialog.input(), QStringLiteral("{\"n\": 2}"));
  }

  // --- Timeline scope (spec 5.7.4) ---------------------------------------------------------------------------
  void timelineFiltersBySelectedAgentAndTask() {
    QStandardItemModel model;
    for (const auto& [agentId, taskId] :
         std::vector<std::pair<QString, QString>>{{"a1", "t1"}, {"a1", "t2"}, {"a2", "t2"}, {"", ""}}) {
      auto* item = new QStandardItem(agentId + taskId);
      item->setData(agentId, od::ui::ActivityAgentRole);
      item->setData(taskId, od::ui::ActivityTaskRole);
      item->setData(QStringLiteral("tool_call"), od::ui::ActivityTypeRole);
      model.appendRow(item);
    }
    od::ui::ActivityPanel panel;
    panel.setModel(&model);
    auto* f = panel.filter();
    QCOMPARE(f->rowCount(), 4);
    panel.setSelection(QStringLiteral("a1"), QStringLiteral("t2"));
    QCOMPARE(f->rowCount(), 4);  // whole project until the scope changes
    panel.setScope(od::ui::ActivityPanel::SelectedAgent);
    QCOMPARE(f->rowCount(), 2);
    panel.setScope(od::ui::ActivityPanel::SelectedTask);
    QCOMPARE(f->rowCount(), 2);
    panel.setSelection(QStringLiteral("a1"), QStringLiteral("t1"));
    QCOMPARE(f->rowCount(), 1);
    panel.setScope(od::ui::ActivityPanel::WholeProject);
    QCOMPARE(f->rowCount(), 4);
  }
};

QTEST_MAIN(AgentViewsTest)
#include "AgentViewsTest.moc"
