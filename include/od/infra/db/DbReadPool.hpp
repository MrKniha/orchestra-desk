#pragma once

#include <exception>
#include <filesystem>
#include <functional>
#include <string>
#include <type_traits>
#include <utility>

#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QThreadPool>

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
    QPointer<QObject> guard(context);
    pool_.start(
        [this, query = std::move(query), guard, done = std::move(done), onError = std::move(onError)]() mutable {
          try {
            Result result = query(connection());
            if (guard) {
              QMetaObject::invokeMethod(
                  guard, [done = std::move(done), result = std::move(result)]() mutable { done(std::move(result)); },
                  Qt::QueuedConnection);
            }
          } catch (const std::exception& e) {
            if (guard && onError) {
              QMetaObject::invokeMethod(
                  guard, [onError = std::move(onError), msg = std::string(e.what())] { onError(msg); },
                  Qt::QueuedConnection);
            }
          }
        });
  }

  void waitForDone() { pool_.waitForDone(); }

 private:
  Database& connection();  // per pool thread

  std::filesystem::path path_;
  QThreadPool pool_;
};

}  // namespace od::infra::db
