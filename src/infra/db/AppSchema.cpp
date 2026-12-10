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

// Project databases (spec 9.2) share the chat, activity and audit tables, so the same repositories work on both,
// and add the tables of agents, tasks, handoffs, artifacts and project-level skills, MCP servers and grants.
constexpr std::string_view kProjectV4 = R"sql(
CREATE TABLE agents(
  id          TEXT PRIMARY KEY,
  name        TEXT NOT NULL,
  role        TEXT NOT NULL DEFAULT '',
  parent_id   TEXT REFERENCES agents(id) ON DELETE SET NULL,
  model       TEXT,
  state       TEXT NOT NULL,
  config_json TEXT NOT NULL DEFAULT '{}',
  created_us  INTEGER NOT NULL,
  updated_us  INTEGER NOT NULL
);
CREATE TABLE agent_state_history(
  seq      INTEGER PRIMARY KEY AUTOINCREMENT,
  agent_id TEXT NOT NULL REFERENCES agents(id) ON DELETE CASCADE,
  state    TEXT NOT NULL,
  reason   TEXT NOT NULL DEFAULT '',
  time_us  INTEGER NOT NULL
);
CREATE INDEX agent_state_history_agent ON agent_state_history(agent_id, seq);

CREATE TABLE tasks(
  id           TEXT PRIMARY KEY,
  title        TEXT NOT NULL,
  description  TEXT NOT NULL DEFAULT '',
  agent_id     TEXT REFERENCES agents(id) ON DELETE SET NULL,
  status       TEXT NOT NULL,
  priority     INTEGER NOT NULL DEFAULT 0,
  attempts     INTEGER NOT NULL DEFAULT 0,
  max_attempts INTEGER NOT NULL DEFAULT 3,
  input_json   TEXT NOT NULL DEFAULT '{}',
  output_json  TEXT NOT NULL DEFAULT '{}',
  created_us   INTEGER NOT NULL,
  updated_us   INTEGER NOT NULL
);
CREATE TABLE task_dependencies(
  task_id    TEXT NOT NULL REFERENCES tasks(id) ON DELETE CASCADE,
  depends_on TEXT NOT NULL REFERENCES tasks(id) ON DELETE CASCADE,
  PRIMARY KEY(task_id, depends_on)
);

CREATE TABLE handoffs(
  id          TEXT PRIMARY KEY,
  from_agent  TEXT,
  to_agent    TEXT,
  task_id     TEXT,
  prompt_json TEXT NOT NULL,
  status      TEXT NOT NULL,
  created_us  INTEGER NOT NULL,
  decided_us  INTEGER
);
CREATE TABLE agent_messages(
  seq         INTEGER PRIMARY KEY AUTOINCREMENT,
  id          TEXT NOT NULL UNIQUE,
  from_agent  TEXT,
  to_agent    TEXT,
  topic       TEXT NOT NULL DEFAULT '',
  body_json   TEXT NOT NULL,
  trust_level TEXT NOT NULL,
  time_us     INTEGER NOT NULL
);

-- Artifacts (spec 9.2): every change is a new immutable version; files live in artifacts/<id>/v<N>/.
CREATE TABLE artifacts(
  id              TEXT PRIMARY KEY,
  name            TEXT NOT NULL UNIQUE,
  current_version INTEGER NOT NULL DEFAULT 0,
  created_us      INTEGER NOT NULL,
  updated_us      INTEGER NOT NULL
);
CREATE TABLE artifact_versions(
  artifact_id    TEXT NOT NULL REFERENCES artifacts(id) ON DELETE CASCADE,
  version        INTEGER NOT NULL,
  file_name      TEXT NOT NULL,
  size           INTEGER NOT NULL,
  sha256         TEXT NOT NULL,
  author         TEXT NOT NULL,
  task_id        TEXT,
  parent_version INTEGER,
  note           TEXT NOT NULL DEFAULT '',
  created_us     INTEGER NOT NULL,
  PRIMARY KEY(artifact_id, version)
);
CREATE TRIGGER artifact_versions_immutable BEFORE UPDATE ON artifact_versions
BEGIN SELECT RAISE(ABORT, 'artifact versions are immutable'); END;
CREATE TABLE artifact_provenance(
  artifact_id TEXT NOT NULL,
  version     INTEGER NOT NULL,
  kind        TEXT NOT NULL,
  ref         TEXT NOT NULL,
  detail_json TEXT NOT NULL DEFAULT '{}',
  FOREIGN KEY(artifact_id, version) REFERENCES artifact_versions(artifact_id, version) ON DELETE CASCADE
);
CREATE INDEX artifact_provenance_version ON artifact_provenance(artifact_id, version);
CREATE VIRTUAL TABLE artifacts_fts USING fts5(
  artifact_id UNINDEXED, name, content, tokenize='unicode61 remove_diacritics 2');

CREATE TABLE permission_grants(
  id         TEXT PRIMARY KEY,
  kind       TEXT NOT NULL,
  scope_id   TEXT NOT NULL,
  tool       TEXT NOT NULL,
  risk       TEXT NOT NULL,
  target     TEXT NOT NULL DEFAULT '',
  created_us INTEGER NOT NULL
);
-- Skills and MCP servers that came with the project (an import): off and untrusted until the user approves them.
CREATE TABLE project_skills(
  name    TEXT PRIMARY KEY,
  version TEXT NOT NULL DEFAULT '',
  source  TEXT NOT NULL,
  enabled INTEGER NOT NULL DEFAULT 0,
  trusted INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE project_mcp_servers(
  name        TEXT PRIMARY KEY,
  source      TEXT NOT NULL,
  config_json TEXT NOT NULL DEFAULT '{}',
  enabled     INTEGER NOT NULL DEFAULT 0,
  trusted     INTEGER NOT NULL DEFAULT 0
);
)sql";

constexpr std::array kProjectMigrations{
    Migration{1, "initial", kV1},
    Migration{2, "conversations", kV2},
    Migration{3, "audit_log", kV3},
    Migration{4, "project", kProjectV4},
};

}  // namespace

std::span<const Migration> appMigrations() {
  return kMigrations;
}

std::span<const Migration> projectMigrations() {
  return kProjectMigrations;
}

}  // namespace od::infra::db
