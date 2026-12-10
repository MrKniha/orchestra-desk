#pragma once

#include <exception>
#include <filesystem>
#include <functional>
#include <string>
#include <type_traits>
#include <utility>

#include <QObject>
#include <QThreadPool>

#include "od/core/util/Inbox.hpp"
#include "od/infra/db/Database.hpp"

namespace od::infra::db {

// Read-only queries off the GUI thread (ADR-0002, ADR-0006). Each pool thread keeps its own
// read-only connection. Results are delivered on the thread of `context` via a queued call,
// and dropped if `context` was destroyed meanwhile.
class DbReadPool {
 public:
  explicit DbReadPool(std::filesystem::path path, int threads = 2);
  ~DbReadPool();  // waits for running queries

  DbReadPool(const DbReadPool&) = delete;
  DbReadPool& operator=(const DbReadPool&) = delete;
  DbReadPool(DbReadPool&&) = delete;
  DbReadPool& operator=(DbReadPool&&) = delete;

  using ErrorCallback = std::function<void(const std::string&)>;

  template <typename Query, typename Done>
  void read(Query query, QObject* context, Done done, ErrorCallback onError = {}) {
    using Result = std::invoke_result_t<Query, Database&>;
    const auto inbox = core::util::Inbox::of(context);
    std::function<void()> task = [this, query = std::move(query), inbox, done = std::move(done),
                                  onError = std::move(onError)]() mutable {
      core::util::handoffFence();
      try {
        Result result = query(connection());
        inbox.post([done = std::move(done), result = std::move(result)]() mutable { done(std::move(result)); });
      } catch (const std::exception& e) {
        if (onError) {
          inbox.post([onError = std::move(onError), msg = std::string(e.what())] { onError(msg); });
        }
      }
    };
    core::util::handoffFence();
    pool_.start(std::move(task));
  }

  void waitForDone() { pool_.waitForDone(); }

 private:
  Database& connection();  // per pool thread

  std::filesystem::path path_;
  QThreadPool pool_;
};

}  // namespace od::infra::db
