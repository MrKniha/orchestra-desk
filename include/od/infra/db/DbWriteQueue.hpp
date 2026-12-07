#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include "od/infra/db/Database.hpp"

namespace od::infra::db {

// The single DB writer thread (ADR-0002, ADR-0005). Jobs are batched into one transaction:
// a batch is committed when it reaches maxBatch jobs or flushInterval after its first job.
// Each job runs inside its own SAVEPOINT, so a failing job is rolled back alone and reported.
class DbWriteQueue {
 public:
  using Job = std::function<void(Database&)>;
  using Opener = std::function<Database()>;  // runs on the writer thread
  using ErrorHandler = std::function<void(const std::string&)>;

  struct Options {
    std::chrono::milliseconds flushInterval{50};
    std::size_t maxBatch = 100;
  };

  DbWriteQueue(Opener opener, Options options, ErrorHandler onError = {});
  ~DbWriteQueue();  // drains pending jobs, then stops

  DbWriteQueue(const DbWriteQueue&) = delete;
  DbWriteQueue& operator=(const DbWriteQueue&) = delete;
  DbWriteQueue(DbWriteQueue&&) = delete;
  DbWriteQueue& operator=(DbWriteQueue&&) = delete;

  // Thread-safe, never blocks on I/O.
  void post(Job job);

  // Blocks until every job posted before the call is committed. Never call from the GUI thread.
  void flush();

  [[nodiscard]] std::uint64_t committedBatches() const;
  [[nodiscard]] std::uint64_t failedJobs() const;

 private:
  void run(const Opener& opener);
  void report(const std::string& message);

  Options options_;
  ErrorHandler onError_;
  mutable std::mutex mutex_;
  std::condition_variable wake_;
  std::condition_variable done_;
  std::deque<Job> queue_;
  std::uint64_t posted_ = 0;
  std::uint64_t completed_ = 0;
  std::uint64_t batches_ = 0;
  std::uint64_t failed_ = 0;
  std::uint64_t flushTarget_ = 0;
  bool stop_ = false;
  std::thread thread_;
};

}  // namespace od::infra::db
