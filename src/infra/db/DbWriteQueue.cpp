#include "od/infra/db/DbWriteQueue.hpp"

#include <exception>
#include <optional>
#include <vector>

namespace od::infra::db {

DbWriteQueue::DbWriteQueue(Opener opener, Options options, ErrorHandler onError)
    : options_(options), onError_(std::move(onError)) {
  thread_ = std::thread([this, opener = std::move(opener)] { run(opener); });
}

DbWriteQueue::~DbWriteQueue() {
  {
    const std::lock_guard lock(mutex_);
    stop_ = true;
  }
  wake_.notify_all();
  thread_.join();
}

void DbWriteQueue::post(Job job) {
  {
    const std::lock_guard lock(mutex_);
    queue_.push_back(std::move(job));
    ++posted_;
  }
  wake_.notify_one();
}

void DbWriteQueue::flush() {
  std::unique_lock lock(mutex_);
  const auto target = posted_;
  flushTarget_ = std::max(flushTarget_, target);
  wake_.notify_one();
  done_.wait(lock, [&] { return completed_ >= target; });
}

std::uint64_t DbWriteQueue::committedBatches() const {
  const std::lock_guard lock(mutex_);
  return batches_;
}

std::uint64_t DbWriteQueue::failedJobs() const {
  const std::lock_guard lock(mutex_);
  return failed_;
}

void DbWriteQueue::report(const std::string& message) {
  if (onError_) {
    onError_(message);
  }
}

void DbWriteQueue::run(const Opener& opener) {
  std::optional<Database> db;
  try {
    db.emplace(opener());
  } catch (const std::exception& e) {
    report(std::string("db writer: open failed: ") + e.what());
  }

  std::vector<Job> batch;
  for (;;) {
    {
      std::unique_lock lock(mutex_);
      wake_.wait(lock, [&] { return stop_ || !queue_.empty(); });
      if (queue_.empty() && stop_) {
        return;
      }
      // Collect a batch: wait for more jobs until full, deadline, flush request or stop.
      const auto deadline = std::chrono::steady_clock::now() + options_.flushInterval;
      wake_.wait_until(lock, deadline,
                       [&] { return stop_ || queue_.size() >= options_.maxBatch || flushTarget_ > completed_; });
      const auto n = std::min(queue_.size(), options_.maxBatch);
      batch.assign(std::make_move_iterator(queue_.begin()),
                   std::make_move_iterator(queue_.begin() + static_cast<std::ptrdiff_t>(n)));
      queue_.erase(queue_.begin(), queue_.begin() + static_cast<std::ptrdiff_t>(n));
    }

    std::uint64_t failed = 0;
    bool committed = false;
    if (!db) {
      failed = batch.size();
      report("db writer: no database, dropping batch");
    } else {
      try {
        Transaction tx(*db);
        for (auto& job : batch) {
          db->exec("SAVEPOINT job");
          try {
            job(*db);
            db->exec("RELEASE job");
          } catch (const std::exception& e) {
            db->exec("ROLLBACK TO job; RELEASE job");
            ++failed;
            report(std::string("db writer: job failed: ") + e.what());
          }
        }
        tx.commit();
        committed = true;
      } catch (const std::exception& e) {
        failed = batch.size();
        report(std::string("db writer: batch failed: ") + e.what());
      }
    }

    {
      const std::lock_guard lock(mutex_);
      completed_ += batch.size();
      failed_ += failed;
      if (committed) {
        ++batches_;
      }
    }
    batch.clear();
    done_.notify_all();
  }
}

}  // namespace od::infra::db
