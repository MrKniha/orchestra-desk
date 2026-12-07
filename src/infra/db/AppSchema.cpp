#include "od/infra/db/AppSchema.hpp"

#include <array>

namespace od::infra::db {
namespace {

constexpr std::string_view kV1 = R"sql(
CREATE TABLE meta(
  key   TEXT PRIMARY KEY,
  value TEXT NOT NULL
);

CREATE TABLE settings(
  key        TEXT PRIMARY KEY,
  value_json TEXT NOT NULL,
  updated_us INTEGER NOT NULL
);

-- Append-only activity log (ADR-0003). seq (rowid) gives a stable paging cursor.
CREATE TABLE events(
  seq               INTEGER PRIMARY KEY AUTOINCREMENT,
  id                TEXT NOT NULL UNIQUE,
  project_id        TEXT NOT NULL,
  agent_id          TEXT,
  task_id           TEXT,
  parent_event_id   TEXT,
  wall_time_us      INTEGER NOT NULL,
  monotonic_time_us INTEGER NOT NULL,
  type              TEXT NOT NULL,
  status            TEXT NOT NULL,
  summary           TEXT NOT NULL,
  input_json        TEXT NOT NULL DEFAULT '',
  output_json       TEXT NOT NULL DEFAULT '',
  duration_ms       INTEGER,
  trust_level       TEXT NOT NULL
);
CREATE INDEX events_project_time ON events(project_id, wall_time_us);
CREATE INDEX events_agent_time   ON events(agent_id, wall_time_us);
CREATE INDEX events_task         ON events(task_id);

CREATE TRIGGER events_no_update BEFORE UPDATE ON events
BEGIN SELECT RAISE(ABORT, 'events are append-only'); END;
CREATE TRIGGER events_no_delete BEFORE DELETE ON events
BEGIN SELECT RAISE(ABORT, 'events are append-only'); END;
)sql";

constexpr std::array kMigrations{
    Migration{1, "initial", kV1},
};

}  // namespace

std::span<const Migration> appMigrations() {
  return kMigrations;
}

}  // namespace od::infra::db
