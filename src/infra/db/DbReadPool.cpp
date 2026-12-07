#include "od/infra/db/DbReadPool.hpp"

#include <map>

namespace od::infra::db {

DbReadPool::DbReadPool(std::filesystem::path path, int threads) : path_(std::move(path)) {
  pool_.setMaxThreadCount(threads);
  pool_.setExpiryTimeout(-1);  // keep threads, and so their connections, alive
}

DbReadPool::~DbReadPool() {
  pool_.waitForDone();
}

Database& DbReadPool::connection() {
  // One connection per (thread, database file); destroyed when the pool thread exits.
  thread_local std::map<std::filesystem::path, Database> connections;
  auto it = connections.find(path_);
  if (it == connections.end()) {
    it = connections.emplace(path_, Database::open(path_, {.readOnly = true})).first;
  }
  return it->second;
}

}  // namespace od::infra::db
