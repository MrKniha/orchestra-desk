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

// Standalone chats (spec 5.2.5) as trees of messages (spec 6.3 branching) + FTS5 search (spec 5.2.3).
constexpr std::string_view kV2 = R"sql(
CREATE TABLE conversations(
  id             TEXT PRIMARY KEY,
  project_id     TEXT,
  title          TEXT NOT NULL,
  created_us     INTEGER NOT NULL,
  updated_us     INTEGER NOT NULL,
  pinned         INTEGER NOT NULL DEFAULT 0,
  active_leaf_id TEXT
);
CREATE INDEX conversations_recent ON conversations(project_id, pinned DESC, updated_us DESC);

CREATE TABLE messages(
  id              TEXT PRIMARY KEY,
  conversation_id TEXT NOT NULL REFERENCES conversations(id) ON DELETE CASCADE,
  parent_id       TEXT REFERENCES messages(id) ON DELETE CASCADE,
  role            TEXT NOT NULL CHECK (role IN ('user','assistant','system','tool')),
  text            TEXT NOT NULL,
  created_us      INTEGER NOT NULL,
  model           TEXT
);
CREATE INDEX messages_conversation ON messages(conversation_id, created_us);
CREATE INDEX messages_parent ON messages(parent_id, created_us);

-- remove_diacritics 2: "zlty" finds "žltý".
CREATE VIRTUAL TABLE messages_fts USING fts5(
  text, content='messages', content_rowid='rowid', tokenize='unicode61 remove_diacritics 2');
CREATE TRIGGER messages_ai AFTER INSERT ON messages BEGIN
  INSERT INTO messages_fts(rowid, text) VALUES (new.rowid, new.text);
END;
CREATE TRIGGER messages_ad AFTER DELETE ON messages BEGIN
  INSERT INTO messages_fts(messages_fts, rowid, text) VALUES ('delete', old.rowid, old.text);
END;
CREATE TRIGGER messages_au AFTER UPDATE OF text ON messages BEGIN
  INSERT INTO messages_fts(messages_fts, rowid, text) VALUES ('delete', old.rowid, old.text);
  INSERT INTO messages_fts(rowid, text) VALUES (new.rowid, new.text);
END;

CREATE VIRTUAL TABLE conversations_fts USING fts5(
  title, content='conversations', content_rowid='rowid', tokenize='unicode61 remove_diacritics 2');
CREATE TRIGGER conversations_ai AFTER INSERT ON conversations BEGIN
  INSERT INTO conversations_fts(rowid, title) VALUES (new.rowid, new.title);
END;
CREATE TRIGGER conversations_ad AFTER DELETE ON conversations BEGIN
  INSERT INTO conversations_fts(conversations_fts, rowid, title) VALUES ('delete', old.rowid, old.title);
END;
CREATE TRIGGER conversations_au AFTER UPDATE OF title ON conversations BEGIN
  INSERT INTO conversations_fts(conversations_fts, rowid, title) VALUES ('delete', old.rowid, old.title);
  INSERT INTO conversations_fts(rowid, title) VALUES (new.rowid, new.title);
END;
)sql";

// Audit log (spec 11.4): append-only, hash chain per project (ADR-0008).
constexpr std::string_view kV3 = R"sql(
CREATE TABLE audit_log(
  seq             INTEGER PRIMARY KEY AUTOINCREMENT,
  project_id      TEXT NOT NULL,
  time_us         INTEGER NOT NULL,
  actor           TEXT NOT NULL,
  action          TEXT NOT NULL,
  target          TEXT NOT NULL,
  params_json     TEXT NOT NULL,
  decision        TEXT NOT NULL,
  decision_source TEXT NOT NULL,
  result          TEXT NOT NULL,
  prev_hash       TEXT NOT NULL,
  hash            TEXT NOT NULL
);
CREATE INDEX audit_project ON audit_log(project_id, seq);

CREATE TRIGGER audit_no_update BEFORE UPDATE ON audit_log
BEGIN SELECT RAISE(ABORT, 'audit_log is append-only'); END;
CREATE TRIGGER audit_no_delete BEFORE DELETE ON audit_log
BEGIN SELECT RAISE(ABORT, 'audit_log is append-only'); END;
)sql";

constexpr std::array kMigrations{
    Migration{1, "initial", kV1},
    Migration{2, "conversations", kV2},
    Migration{3, "audit_log", kV3},
};

}  // namespace

std::span<const Migration> appMigrations() {
  return kMigrations;
}

}  // namespace od::infra::db
