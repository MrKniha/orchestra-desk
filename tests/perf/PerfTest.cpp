// M10 performance and load tests (spec 12.1, 12.2, 13.5). Each test prints what it measured, so CI logs show the
// trend, and fails when a budget is broken. Budgets grow under sanitizers and on CI machines (see budget()).
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>

#include <QApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QLineEdit>
#include <QListView>
#include <QPushButton>
#include <QScrollBar>
#include <QTest>

#include "od/core/events/EventBus.hpp"
#include "od/core/providers/MockProvider.hpp"
#include "od/infra/db/ActivityRepository.hpp"
#include "od/infra/db/ConversationRepository.hpp"
#include "od/infra/db/Database.hpp"
#include "od/infra/db/DbWriteQueue.hpp"
#include "od/ui/MainWindow.hpp"
#include "od/ui/activity/ActivityPanel.hpp"
#include "od/ui/projects/ProjectPages.hpp"

#include "AppContext.hpp"
#include "ChatController.hpp"
#include "ProjectsManager.hpp"
#include "Shell.hpp"
#include "UiWatchdog.hpp"

namespace fs = std::filesystem;
using od::core::events::ActivityEvent;
using od::core::events::EventType;

namespace {

bool underSanitizer() {
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
  return true;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
  return true;
#else
  return false;
#endif
#else
  return false;
#endif
}

// Spec budgets are for the reference machine. Shared CI runners and sanitizers are slower; the factor keeps the
// test meaningful there (a 10x regression still fails) without flaking.
qint64 budget(qint64 specMs) {
  qint64 f = 1;
  if (!qEnvironmentVariableIsEmpty("CI")) f *= 3;
  if (underSanitizer()) f *= 5;
  return specMs * f;
}

std::int64_t residentBytes() {
#if defined(__linux__)
  std::ifstream statm("/proc/self/statm");
  std::int64_t pages = 0;
  std::int64_t resident = 0;
  statm >> pages >> resident;
  return resident * 4096;
#else
  return -1;
#endif
}

template <typename Pred>
bool waitFor(Pred pred, int ms = 20000) {
  return QTest::qWaitFor(pred, ms);
}

}  // namespace

class PerfTest : public QObject {
  Q_OBJECT

 private:
  fs::path base_;
  std::unique_ptr<od::app::AppContext> ctx_;

  od::app::AppOptions options() const {
    od::app::AppOptions opt;
    opt.dataDir = base_;
    opt.consoleLog = false;
    opt.useOsKeychain = false;
    opt.env = {};
    return opt;
  }

  // Creates a project through the wizard and returns its id.
  std::string newProject(od::app::Shell& shell, const QString& name) {
    shell.newProject();
    auto* wizard = shell.window().findChild<od::ui::NewProjectDialog*>();
    if (wizard == nullptr) return {};
    wizard->nameField()->setText(name);
    QTest::mouseClick(wizard->createButton(), Qt::LeftButton);
    if (!waitFor([&] { return shell.activeProject() != nullptr; })) return {};
    return shell.activeProject()->info.id;
  }

 private slots:
  void init() {
    base_ = fs::temp_directory_path() / "od_perf";
    fs::remove_all(base_);
    ctx_ = std::make_unique<od::app::AppContext>(options());
  }

  void cleanup() {
    ctx_.reset();
    std::error_code ec;
    fs::remove_all(base_, ec);
  }

  // Spec 12.2.1: a blocked GUI thread is reported with its duration (and its stack on Linux and macOS).
  void watchdogReportsABlockedLoop() {
    std::mutex m;
    std::vector<od::app::UiWatchdog::Stall> stalls;
    // A generous threshold: shared CI runners (macOS) preempt an idle loop for up to ~100 ms.
    od::app::UiWatchdog dog(
        [&](const od::app::UiWatchdog::Stall& s) {
          const std::lock_guard lock(m);
          stalls.push_back(s);
        },
        std::chrono::milliseconds(250));
    QTest::qWait(200);  // an idle loop answers in time
    {
      const std::lock_guard lock(m);
      QVERIFY2(stalls.empty(), std::to_string(stalls.empty() ? 0 : stalls.front().ms).c_str());
    }
    QTimer::singleShot(0, [] { std::this_thread::sleep_for(std::chrono::milliseconds(500)); });
    QVERIFY(waitFor([&] { return dog.stalls() >= 1; }, 3000));
    const std::lock_guard lock(m);
    QVERIFY(stalls.back().ms >= 250);
#if defined(__linux__) || defined(__APPLE__)
    QVERIFY2(!stalls.front().stack.empty(), "no stack trace");
#endif
  }

  // Spec 12.1: cold start to an interactive window <= 1.5 s.
  void coldStartToInteractiveWindow() {
    ctx_.reset();
    fs::remove_all(base_);
    QElapsedTimer t;
    t.start();
    ctx_ = std::make_unique<od::app::AppContext>(options());
    od::app::Shell shell(*ctx_);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell.window()));
    QCoreApplication::processEvents();
    const qint64 ms = t.elapsed();
    qInfo("cold start: %lld ms (budget %lld)", ms, budget(1500));
    QVERIFY(ms <= budget(1500));
  }
  // Acceptance 9: memory in idle <= 200 MB (Linux; spec assumption 13 allows +30 % on CI).
  void idleMemory() {
#if !defined(__linux__)
    QSKIP("RSS is read from /proc");
#else
    if (underSanitizer()) {
      QSKIP("sanitizers inflate memory");
    }
    od::app::Shell shell(*ctx_);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell.window()));
    QTest::qWait(1000);
    const std::int64_t mb = residentBytes() / (1024 * 1024);
    const std::int64_t limit = qEnvironmentVariableIsEmpty("CI") ? 200 : 260;
    qInfo("idle memory: %lld MB (budget %lld)", static_cast<long long>(mb), static_cast<long long>(limit));
    QVERIFY(mb <= limit);
#endif
  }

  // Acceptance 7: while an answer streams into the chat, the GUI loop runs a 4 ms probe less than 16 ms late in
  // the 99th percentile.
  void streamingKeepsTheLoopResponsive() {
    od::app::Shell shell(*ctx_);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell.window()));
    std::string text;
    for (int i = 0; i < 400; ++i) {
      text += "Odsek " + std::to_string(i) + ": **tučné**, `kód` a [odkaz](https://example.org).\n\n";
    }
    od::core::providers::MockProvider mock(
        nlohmann::json{{"intervalMs", 1},
                       {"chunkChars", 6},
                       {"responses", nlohmann::json::array({{{"steps", nlohmann::json::array({{{"text", text}}})}}})}});
    shell.chat().setProvider(&mock, "mock-1");
    std::vector<qint64> lateUs;
    QElapsedTimer clock;
    clock.start();
    qint64 due = -1;
    QTimer probe;
    probe.setTimerType(Qt::PreciseTimer);
    probe.setInterval(4);
    connect(&probe, &QTimer::timeout, this, [&] {
      const qint64 now = clock.nsecsElapsed() / 1000;
      if (due >= 0) {
        lateUs.push_back(std::max<qint64>(0, now - due));
      }
      due = now + 4000;
    });
    probe.start();
    // A real event loop: QTest::qWaitFor sleeps between rounds, which would count as lateness.
    QEventLoop loop;
    connect(&shell.chat(), &od::app::ChatController::generatingChanged, &loop, [&loop](bool on) {
      if (!on) loop.quit();
    });
    QTimer::singleShot(120000, &loop, &QEventLoop::quit);
    shell.chat().sendUserMessage(QStringLiteral("Napíš dlhú odpoveď"));
    loop.exec();
    probe.stop();
    QVERIFY(!shell.chat().isGenerating());
    QVERIFY(lateUs.size() > 50);
    std::sort(lateUs.begin(), lateUs.end());
    const qint64 p99 = lateUs[lateUs.size() * 99 / 100];
    qInfo("streaming: %zu probes, p99 lateness %lld us (budget %lld ms)", lateUs.size(), p99, budget(16));
    QVERIFY(p99 <= budget(16) * 1000);
  }

  // Spec 12.1 and 13.5: a project with 100k events opens to its overview within 1 s, and the timeline scrolls
  // through pages of them without blocking the GUI thread.
  void projectWith100kEvents() {
    od::app::Shell shell(*ctx_);
    const auto id = newProject(shell, QStringLiteral("Big"));
    QVERIFY(!id.empty());
    const auto writer = shell.activeProject()->writer;
    QElapsedTimer t;
    t.start();
    writer->post([id](od::infra::db::Database& db) {
      ActivityEvent e;
      e.projectId = id;
      e.type = EventType::ToolCall;
      e.status = od::core::events::EventStatus::Ok;
      for (int i = 0; i < 100000; ++i) {
        e.id = "e" + std::to_string(i);
        e.wallTimeUs = 1'700'000'000'000'000LL + i * 1000LL;
        e.monotonicTimeUs = i;
        e.agentId = "agent-" + std::to_string(i % 8);
        e.summary = "fs.read file-" + std::to_string(i) + ".txt";
        e.inputJson = "{\"path\":\"file.txt\"}";
        od::infra::db::ActivityRepository::insert(db, e);
      }
    });
    writer->flush();
    qInfo("seeding 100k events: %lld ms", t.elapsed());
    shell.closeProject();

    t.restart();
    shell.openProject(QString::fromStdString(id));
    auto* panel = shell.window().activityPanel();
    QVERIFY(waitFor([&] { return shell.activeProject() != nullptr && panel->filter()->rowCount() > 0; }));
    shell.window().showProjectTab(od::ui::MainWindow::OverviewTab);
    QCoreApplication::processEvents();
    const qint64 openMs = t.elapsed();
    qInfo("open project with 100k events to overview: %lld ms (budget %lld)", openMs, budget(1000));
    QVERIFY(openMs <= budget(1000));

    // Scroll: every page arrives while the watchdog measures the GUI thread.
    std::mutex m;
    qint64 worst = 0;
    od::app::UiWatchdog dog(
        [&](const od::app::UiWatchdog::Stall& s) {
          const std::lock_guard lock(m);
          worst = std::max<qint64>(worst, s.ms);
        },
        std::chrono::milliseconds(32));
    shell.window().resize(1280, 800);
    shell.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shell.window()));
    auto* list = panel->list();
    t.restart();
    for (int page = 0; page < 20; ++page) {
      const int before = panel->filter()->rowCount();
      list->doItemsLayout();  // what the next paint does: the scroll range covers the rows that just arrived
      list->verticalScrollBar()->setValue(list->verticalScrollBar()->maximum());
      if (!waitFor([&] { return panel->filter()->rowCount() > before; }, 5000)) break;
    }
    const int loaded = panel->filter()->rowCount();
    const std::lock_guard lock(m);
    qInfo("scrolled to %d rows in %lld ms, longest GUI stall %lld ms (frame budget 32, limit %lld)", loaded,
          t.elapsed(), worst, budget(100));
    QVERIFY(loaded >= 2000);
    QVERIFY(worst <= budget(100));
  }

  // Spec 12.1: full-text search in 10k conversations <= 200 ms.
  void searchIn10kConversations() {
    auto& writer = ctx_->dbWriter();
    writer.post([](od::infra::db::Database& db) {
      for (int i = 0; i < 10000; ++i) {
        od::core::chat::ConversationSummary c;
        c.id = "c" + std::to_string(i);
        c.title = "Conversation " + std::to_string(i);
        c.createdUs = c.updatedUs = 1'700'000'000'000'000LL + i;
        od::infra::db::ConversationRepository::create(db, c);
        for (int k = 0; k < 2; ++k) {
          od::core::chat::Message msg;
          msg.id = c.id + "-m" + std::to_string(k);
          msg.conversationId = c.id;
          msg.role = k == 0 ? od::core::chat::Role::User : od::core::chat::Role::Assistant;
          msg.text = "Message about topic " + std::to_string(i % 500) + (i == 4321 ? " quarterly zebra report" : "") +
                     " with some more ordinary words to index";
          msg.createdUs = c.createdUs + k;
          od::infra::db::ConversationRepository::appendMessage(db, msg);
        }
      }
    });
    writer.flush();
    auto db = od::infra::db::Database::open(ctx_->appDbPath());
    std::vector<od::core::chat::SearchHit> hits = od::infra::db::ConversationRepository::search(db, "warm");
    qint64 worst = 0;
    for (const char* q : {"zebra", "topic 42", "ordinary words"}) {
      QElapsedTimer t;
      t.start();
      hits = od::infra::db::ConversationRepository::search(db, q);
      worst = std::max(worst, t.elapsed());
      if (std::string(q) == "zebra") {
        QVERIFY(!hits.empty());
        for (const auto& h : hits) QCOMPARE(h.conversationId, std::string("c4321"));
      }
    }
    qInfo("search in 10k conversations: worst %lld ms (budget %lld)", worst, budget(200));
    QVERIFY(worst <= budget(200));
  }

  // Load: 100k events through the bus are persisted in batches without losing any.
  void hundredThousandEventsThroughTheBus() {
    QElapsedTimer t;
    t.start();
    for (int i = 0; i < 100000; ++i) {
      ActivityEvent e;
      e.type = EventType::Message;
      e.status = od::core::events::EventStatus::Ok;
      e.summary = "event " + std::to_string(i);
      ctx_->eventBus().publish(std::move(e));
    }
    const qint64 publishMs = t.elapsed();
    ctx_->dbWriter().flush();
    auto db = od::infra::db::Database::open(ctx_->appDbPath());
    const std::int64_t count = od::infra::db::ActivityRepository::count(db, "");
    qInfo("100k events: published in %lld ms, persisted in %lld ms (budget %lld)", publishMs, t.elapsed(),
          budget(5000));
    QVERIFY(count >= 100000);
    QVERIFY(t.elapsed() <= budget(5000));
  }
};

QTEST_MAIN(PerfTest)
#include "PerfTest.moc"
