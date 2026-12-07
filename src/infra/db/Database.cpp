#include "od/infra/db/Database.hpp"

#include <utility>

#include <sqlite3.h>

namespace od::infra::db {
namespace {

[[noreturn]] void fail(sqlite3* db, int rc, std::string_view what) {
  std::string msg(what);
  msg += ": ";
  msg += db != nullptr ? sqlite3_errmsg(db) : sqlite3_errstr(rc);
  throw DbError(rc, msg);
}

void check(sqlite3* db, int rc, std::string_view what) {
  if (rc != SQLITE_OK) {
    fail(db, rc, what);
  }
}

}  // namespace

// ---- Statement ----

Statement::Statement(sqlite3* db, std::string_view sql) : db_(db) {
  const int rc = sqlite3_prepare_v3(db, sql.data(), static_cast<int>(sql.size()), 0, &stmt_, nullptr);
  check(db, rc, "prepare");
}

Statement::~Statement() {
  sqlite3_finalize(stmt_);
}

Statement::Statement(Statement&& other) noexcept
    : db_(std::exchange(other.db_, nullptr)), stmt_(std::exchange(other.stmt_, nullptr)) {}

Statement& Statement::operator=(Statement&& other) noexcept {
  if (this != &other) {
    sqlite3_finalize(stmt_);
    db_ = std::exchange(other.db_, nullptr);
    stmt_ = std::exchange(other.stmt_, nullptr);
  }
  return *this;
}

Statement& Statement::bind(int index, std::int64_t value) {
  check(db_, sqlite3_bind_int64(stmt_, index, value), "bind");
  return *this;
}

Statement& Statement::bind(int index, double value) {
  check(db_, sqlite3_bind_double(stmt_, index, value), "bind");
  return *this;
}

Statement& Statement::bind(int index, std::string_view value) {
  check(db_,
        sqlite3_bind_text64(stmt_, index, value.data(), static_cast<sqlite3_uint64>(value.size()), SQLITE_TRANSIENT,
                            SQLITE_UTF8),
        "bind");
  return *this;
}

Statement& Statement::bindNull(int index) {
  check(db_, sqlite3_bind_null(stmt_, index), "bind");
  return *this;
}

Statement& Statement::bind(int index, const std::optional<std::string>& value) {
  return value ? bind(index, std::string_view(*value)) : bindNull(index);
}

Statement& Statement::bind(int index, const std::optional<std::int64_t>& value) {
  return value ? bind(index, *value) : bindNull(index);
}

bool Statement::step() {
  const int rc = sqlite3_step(stmt_);
  if (rc == SQLITE_ROW) {
    return true;
  }
  if (rc == SQLITE_DONE) {
    return false;
  }
  fail(db_, rc, "step");
}

void Statement::run() {
  while (step()) {
  }
  reset();
}

void Statement::reset() {
  sqlite3_reset(stmt_);
  sqlite3_clear_bindings(stmt_);
}

bool Statement::isNull(int column) const {
  return sqlite3_column_type(stmt_, column) == SQLITE_NULL;
}
std::int64_t Statement::int64(int column) const {
  return sqlite3_column_int64(stmt_, column);
}
double Statement::real(int column) const {
  return sqlite3_column_double(stmt_, column);
}

std::string Statement::text(int column) const {
  const auto* p = sqlite3_column_text(stmt_, column);
  const int n = sqlite3_column_bytes(stmt_, column);
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): SQLite returns UTF-8 as unsigned char
  return p != nullptr ? std::string(reinterpret_cast<const char*>(p), static_cast<std::size_t>(n)) : std::string{};
}

std::optional<std::string> Statement::optText(int column) const {
  return isNull(column) ? std::nullopt : std::optional<std::string>(text(column));
}

std::optional<std::int64_t> Statement::optInt64(int column) const {
  return isNull(column) ? std::nullopt : std::optional<std::int64_t>(int64(column));
}

// ---- Database ----

Database Database::open(const std::filesystem::path& path, const OpenOptions& options) {
  sqlite3* raw = nullptr;
  const int flags = (options.readOnly ? SQLITE_OPEN_READONLY : SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE) |
                    SQLITE_OPEN_NOMUTEX | SQLITE_OPEN_EXRESCODE;
  const std::string utf8 = path.string();
  const int rc = sqlite3_open_v2(utf8.c_str(), &raw, flags, nullptr);
  Database db(raw);  // owns raw even on failure
  check(raw, rc, "open " + utf8);
  sqlite3_busy_timeout(raw, options.busyTimeoutMs);
  if (!options.readOnly) {
    db.exec("PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL;");
  }
  db.exec("PRAGMA foreign_keys=ON;");
  return db;
}

Database Database::openInMemory() {
  sqlite3* raw = nullptr;
  const int rc = sqlite3_open_v2(":memory:", &raw, SQLITE_OPEN_READWRITE | SQLITE_OPEN_NOMUTEX, nullptr);
  Database db(raw);
  check(raw, rc, "open :memory:");
  db.exec("PRAGMA foreign_keys=ON;");
  return db;
}

Database::~Database() {
  sqlite3_close_v2(db_);
}

Database::Database(Database&& other) noexcept : db_(std::exchange(other.db_, nullptr)) {}

Database& Database::operator=(Database&& other) noexcept {
  if (this != &other) {
    sqlite3_close_v2(db_);
    db_ = std::exchange(other.db_, nullptr);
  }
  return *this;
}

void Database::exec(std::string_view sql) {
  const std::string copy(sql);  // sqlite3_exec needs a NUL-terminated string
  char* err = nullptr;
  const int rc = sqlite3_exec(db_, copy.c_str(), nullptr, nullptr, &err);
  if (rc != SQLITE_OK) {
    std::string msg = "exec: ";
    msg += err != nullptr ? err : sqlite3_errstr(rc);
    sqlite3_free(err);
    throw DbError(rc, msg);
  }
}

Statement Database::prepare(std::string_view sql) {
  return {db_, sql};
}
std::int64_t Database::lastInsertRowId() const {
  return sqlite3_last_insert_rowid(db_);
}
int Database::changes() const {
  return sqlite3_changes(db_);
}

// ---- Transaction ----

Transaction::Transaction(Database& db, bool immediate) : db_(db) {
  db_.exec(immediate ? "BEGIN IMMEDIATE" : "BEGIN");
}

Transaction::~Transaction() {
  if (!done_) {
    try {
      db_.exec("ROLLBACK");
    } catch (...) {  // NOLINT(bugprone-empty-catch): destructor must not throw
    }
  }
}

void Transaction::commit() {
  db_.exec("COMMIT");
  done_ = true;
}

// ---- Migrations ----

int schemaVersion(Database& db) {
  db.exec(
      "CREATE TABLE IF NOT EXISTS schema_migrations("
      " version INTEGER PRIMARY KEY, name TEXT NOT NULL, applied_at_us INTEGER NOT NULL)");
  auto st = db.prepare("SELECT COALESCE(MAX(version), 0) FROM schema_migrations");
  st.step();
  return static_cast<int>(st.int64(0));
}

int migrate(Database& db, std::span<const Migration> migrations) {
  const int current = schemaVersion(db);
  const int latest = migrations.empty() ? 0 : migrations.back().version;
  if (current > latest) {
    throw DbError(SQLITE_MISMATCH, "database schema v" + std::to_string(current) + " is newer than supported v" +
                                       std::to_string(latest));
  }
  int applied = 0;
  int previous = 0;
  for (const auto& m : migrations) {
    if (m.version <= previous) {
      throw DbError(SQLITE_MISUSE, "migrations must have strictly increasing versions");
    }
    previous = m.version;
    if (m.version <= current) {
      continue;
    }
    Transaction tx(db);
    db.exec(m.sql);
    auto st = db.prepare(
        "INSERT INTO schema_migrations(version, name, applied_at_us)"
        " VALUES(?, ?, CAST((julianday('now') - 2440587.5) * 86400000000 AS INTEGER))");
    st.bind(1, std::int64_t{m.version}).bind(2, m.name).run();
    tx.commit();
    ++applied;
  }
  return applied;
}

}  // namespace od::infra::db
