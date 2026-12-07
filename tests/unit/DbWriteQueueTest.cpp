#include <atomic>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "od/infra/db/DbWriteQueue.hpp"

using namespace od::infra::db;
using namespace std::chrono_literals;

namespace {

DbWriteQueue::Opener fileOpener(const std::filesystem::path& path) {
  return [path] {
    auto db = Database::open(path);
    db.exec("CREATE TABLE IF NOT EXISTS t(x INTEGER)");
    return db;
  };
}

std::int64_t countRows(const std::filesystem::path& path) {
  auto db = Database::open(path, {.readOnly = true});
  auto st = db.prepare("SELECT COUNT(*) FROM t");
  st.step();
  return st.int64(0);
}

std::filesystem::path freshPath(const char* name) {
  auto p = std::filesystem::temp_directory_path() / name;
  for (const char* suffix : {"", "-wal", "-shm"}) {
    std::filesystem::remove(p.string() + suffix);
  }
  return p;
}

}  // namespace

TEST(DbWriteQueue, BatchesUpToMaxBatch) {
  const auto path = freshPath("od_queue_batch.db");
  DbWriteQueue q(fileOpener(path), {.flushInterval = 1s, .maxBatch = 100});
  for (int i = 0; i < 250; ++i) {
    q.post([i](Database& db) { db.prepare("INSERT INTO t VALUES(?)").bind(1, std::int64_t{i}).run(); });
  }
  q.flush();
  EXPECT_EQ(countRows(path), 250);
  EXPECT_GE(q.committedBatches(), 3U);  // 250 jobs cannot fit in fewer than 3 batches of 100
  EXPECT_EQ(q.failedJobs(), 0U);
}

TEST(DbWriteQueue, FlushesAfterIntervalWithoutExplicitFlush) {
  const auto path = freshPath("od_queue_interval.db");
  DbWriteQueue q(fileOpener(path), {.flushInterval = 20ms, .maxBatch = 100});
  q.post([](Database& db) { db.exec("INSERT INTO t VALUES(1)"); });
  for (int i = 0; i < 100 && q.committedBatches() == 0; ++i) {
    std::this_thread::sleep_for(10ms);
  }
  EXPECT_EQ(q.committedBatches(), 1U);
}

TEST(DbWriteQueue, FailingJobIsIsolated) {
  const auto path = freshPath("od_queue_fail.db");
  std::vector<std::string> errors;
  std::mutex m;
  DbWriteQueue q(fileOpener(path), {}, [&](const std::string& e) {
    const std::lock_guard lock(m);
    errors.push_back(e);
  });
  q.post([](Database& db) { db.exec("INSERT INTO t VALUES(1)"); });
  q.post([](Database& db) {
    db.exec("INSERT INTO t VALUES(2)");
    throw std::runtime_error("boom");
  });
  q.post([](Database& db) { db.exec("INSERT INTO t VALUES(3)"); });
  q.flush();
  EXPECT_EQ(countRows(path), 2);
  EXPECT_EQ(q.failedJobs(), 1U);
  ASSERT_EQ(errors.size(), 1U);
  EXPECT_NE(errors[0].find("boom"), std::string::npos);
}

TEST(DbWriteQueue, DestructorDrainsPendingJobs) {
  const auto path = freshPath("od_queue_drain.db");
  {
    DbWriteQueue q(fileOpener(path), {.flushInterval = 10s, .maxBatch = 1000});
    for (int i = 0; i < 10; ++i) {
      q.post([](Database& db) { db.exec("INSERT INTO t VALUES(1)"); });
    }
  }
  EXPECT_EQ(countRows(path), 10);
}

TEST(DbWriteQueue, ConcurrentProducers) {
  const auto path = freshPath("od_queue_mt.db");
  DbWriteQueue q(fileOpener(path), {.flushInterval = 5ms, .maxBatch = 64});
  std::vector<std::thread> producers;
  for (int t = 0; t < 4; ++t) {
    producers.emplace_back([&q] {
      for (int i = 0; i < 200; ++i) {
        q.post([](Database& db) { db.exec("INSERT INTO t VALUES(1)"); });
      }
    });
  }
  for (auto& p : producers) {
    p.join();
  }
  q.flush();
  EXPECT_EQ(countRows(path), 800);
}

TEST(DbWriteQueue, OpenFailureIsReportedNotFatal) {
  std::atomic<int> errors{0};
  DbWriteQueue q([]() -> Database { throw DbError(1, "cannot open"); }, {}, [&](const std::string&) { ++errors; });
  q.post([](Database&) {});
  q.flush();
  EXPECT_EQ(q.failedJobs(), 1U);
  EXPECT_GE(errors.load(), 2);
}
