#include <string>
#include <vector>

#include <QCoreApplication>
#include <QThread>

#include <gtest/gtest.h>

#include "od/core/events/EventBus.hpp"
#include "od/core/util/Clock.hpp"
#include "od/infra/db/ActivityRepository.hpp"
#include "od/infra/db/AppSchema.hpp"
#include "od/infra/db/DbWriteQueue.hpp"
#include "od/infra/logging/Redactor.hpp"

using namespace od::core::events;
using od::core::util::ManualClock;
using od::core::util::UuidV7Generator;
using namespace od::infra::db;

namespace {

ActivityEvent makeEvent(const std::string& project, EventType type, const std::string& summary) {
  ActivityEvent e;
  e.projectId = project;
  e.type = type;
  e.status = EventStatus::Ok;
  e.summary = summary;
  return e;
}

struct BusFixture : ::testing::Test {
  ManualClock clock;
  UuidV7Generator ids{clock, 1};
  od::infra::logging::Redactor redactor;
  EventBus bus{clock, ids, [this](std::string_view t) { return redactor.redact(t); }};
};

}  // namespace

TEST_F(BusFixture, AssignsIdTimestampsAndRedacts) {
  std::vector<ActivityEvent> sunk;
  bus.addSink([&](const ActivityEvent& e) { sunk.push_back(e); });
  auto in = makeEvent("p1", EventType::ToolCall, "call with token=abc123");
  in.inputJson = R"({"api_key":"sk-ant-abcdefghijklmnopqrstu"})";
  const auto out = bus.publish(in);

  EXPECT_TRUE(od::core::util::isUuidV7(out.id));
  EXPECT_EQ(out.wallTimeUs, clock.wallTimeUs());
  EXPECT_EQ(out.summary, "call with token=[REDACTED]");
  EXPECT_EQ(out.inputJson.find("abcdefghijklmnopqrstu"), std::string::npos);
  ASSERT_EQ(sunk.size(), 1U);
  EXPECT_EQ(sunk[0].id, out.id);
}

TEST_F(BusFixture, ReasoningContentIsNeverKept) {
  auto in = makeEvent("p1", EventType::ModelReasoned, "Model uvažoval (3 s)");
  in.inputJson = "secret chain of thought";
  in.outputJson = "more thoughts";
  const auto out = bus.publish(in);
  EXPECT_TRUE(out.inputJson.empty());
  EXPECT_TRUE(out.outputJson.empty());
}

TEST_F(BusFixture, SignalReachesReceiverInAnotherThreadQueued) {
  int argc = 1;
  char name[] = "test";
  char* argv[] = {name, nullptr};
  QCoreApplication app(argc, argv);

  std::vector<std::string> received;
  QObject receiver;  // lives in the main thread
  QObject::connect(&bus, &EventBus::published, &receiver, [&](const ActivityEvent& e) {
    EXPECT_EQ(QThread::currentThread(), receiver.thread());
    received.push_back(e.summary);
  });

  QThread* worker = QThread::create([this] { bus.publish(makeEvent("p1", EventType::Plan, "from worker")); });
  worker->start();
  worker->wait();
  QCoreApplication::processEvents();
  delete worker;
  ASSERT_EQ(received.size(), 1U);
  EXPECT_EQ(received[0], "from worker");
}

TEST(ActivityRepository, PersistsPagesAndFilters) {
  auto db = Database::openInMemory();
  migrate(db, appMigrations());
  ManualClock clock;
  UuidV7Generator ids(clock, 3);
  EventBus bus(clock, ids, {});
  bus.addSink([&](const ActivityEvent& e) { ActivityRepository::insert(db, e); });

  for (int i = 0; i < 25; ++i) {
    auto e = makeEvent(i % 5 == 0 ? "other" : "p1", EventType::ToolCall, "e" + std::to_string(i));
    if (i % 2 == 0) {
      e.agentId = "agent-a";
    }
    e.durationMs = i;
    clock.advanceUs(1000);
    bus.publish(e);
  }
  EXPECT_EQ(ActivityRepository::count(db, "p1"), 20);

  auto first = ActivityRepository::page(db, {.projectId = "p1", .limit = 8});
  ASSERT_EQ(first.size(), 8U);
  EXPECT_EQ(first.front().summary, "e24");  // newest first
  EXPECT_GT(first.front().seq, first.back().seq);
  EXPECT_EQ(first.front().durationMs, 24);

  auto second = ActivityRepository::page(db, {.projectId = "p1", .beforeSeq = first.back().seq, .limit = 100});
  EXPECT_EQ(second.size(), 12U);
  EXPECT_LT(second.front().seq, first.back().seq);

  auto agent = ActivityRepository::page(db, {.projectId = "p1", .agentId = "agent-a", .limit = 100});
  for (const auto& e : agent) {
    EXPECT_EQ(e.agentId, "agent-a");
  }
  EXPECT_EQ(agent.size(), 10U);  // even i in [0,25) that are not multiples of 5
}

TEST(ActivityRepository, EventsAreAppendOnly) {
  auto db = Database::openInMemory();
  migrate(db, appMigrations());
  ActivityEvent e = makeEvent("p", EventType::Message, "x");
  e.id = "00000000-0000-7000-8000-000000000001";
  ActivityRepository::insert(db, e);
  EXPECT_THROW(db.exec("UPDATE events SET summary = 'tampered'"), DbError);
  EXPECT_THROW(db.exec("DELETE FROM events"), DbError);
  EXPECT_THROW(ActivityRepository::insert(db, e), DbError);  // duplicate id
}
