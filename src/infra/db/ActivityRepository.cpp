#include "od/infra/db/ActivityRepository.hpp"

namespace od::infra::db {

using core::events::ActivityEvent;

// shortcut: prepares per insert; cache the statement per connection if M10 profiling shows it matters.
void ActivityRepository::insert(Database& db, const ActivityEvent& e) {
  auto st = db.prepare(
      "INSERT INTO events(id, project_id, agent_id, task_id, parent_event_id, wall_time_us, monotonic_time_us,"
      " type, status, summary, input_json, output_json, duration_ms, trust_level)"
      " VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?)");
  st.bind(1, e.id)
      .bind(2, e.projectId)
      .bind(3, e.agentId)
      .bind(4, e.taskId)
      .bind(5, e.parentEventId)
      .bind(6, e.wallTimeUs)
      .bind(7, e.monotonicTimeUs)
      .bind(8, core::events::toString(e.type))
      .bind(9, core::events::toString(e.status))
      .bind(10, e.summary)
      .bind(11, e.inputJson)
      .bind(12, e.outputJson)
      .bind(13, e.durationMs)
      .bind(14, core::events::toString(e.trustLevel))
      .run();
}

std::vector<ActivityEvent> ActivityRepository::page(Database& db, const ActivityPageQuery& q) {
  auto st = db.prepare(
      "SELECT seq, id, project_id, agent_id, task_id, parent_event_id, wall_time_us, monotonic_time_us,"
      " type, status, summary, input_json, output_json, duration_ms, trust_level FROM events"
      " WHERE project_id = ?1 AND (?2 IS NULL OR agent_id = ?2) AND (?3 IS NULL OR task_id = ?3)"
      " AND (?4 IS NULL OR seq < ?4) ORDER BY seq DESC LIMIT ?5");
  st.bind(1, q.projectId).bind(2, q.agentId).bind(3, q.taskId).bind(4, q.beforeSeq).bind(5, std::int64_t{q.limit});

  std::vector<ActivityEvent> out;
  while (st.step()) {
    ActivityEvent e;
    e.seq = st.int64(0);
    e.id = st.text(1);
    e.projectId = st.text(2);
    e.agentId = st.optText(3);
    e.taskId = st.optText(4);
    e.parentEventId = st.optText(5);
    e.wallTimeUs = st.int64(6);
    e.monotonicTimeUs = st.int64(7);
    // Unknown strings come only from a newer app version; keep the row readable.
    e.type = core::events::eventTypeFromString(st.text(8)).value_or(core::events::EventType::Message);
    e.status = core::events::eventStatusFromString(st.text(9)).value_or(core::events::EventStatus::Error);
    e.summary = st.text(10);
    e.inputJson = st.text(11);
    e.outputJson = st.text(12);
    e.durationMs = st.optInt64(13);
    e.trustLevel = core::events::trustLevelFromString(st.text(14)).value_or(core::events::TrustLevel::Untrusted);
    out.push_back(std::move(e));
  }
  return out;
}

std::int64_t ActivityRepository::count(Database& db, const std::string& projectId) {
  auto st = db.prepare("SELECT COUNT(*) FROM events WHERE project_id = ?");
  st.bind(1, projectId);
  st.step();
  return st.int64(0);
}

}  // namespace od::infra::db
