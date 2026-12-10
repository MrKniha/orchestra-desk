#include "od/infra/db/AgentRepository.hpp"

#include <nlohmann/json.hpp>

namespace od::infra::db {

using core::agents::AgentMessage;
using core::agents::AgentState;
using core::agents::Task;
using core::agents::TaskStatus;
using nlohmann::json;

namespace {

std::optional<std::string> nonEmpty(const std::string& s) {
  return s.empty() ? std::nullopt : std::optional<std::string>(s);
}

json parseOr(const std::string& text, json fallback) {
  auto j = json::parse(text, nullptr, false);
  return j.is_discarded() ? fallback : j;
}

}  // namespace

void AgentRepository::saveAgent(Database& db, const AgentRecord& a) {
  db.prepare(
        "INSERT INTO agents(id, name, role, parent_id, model, state, config_json, created_us, updated_us) "
        "VALUES(?,?,?,?,?,?,?,?,?) ON CONFLICT(id) DO UPDATE SET name=excluded.name, role=excluded.role, "
        "model=excluded.model, state=excluded.state, config_json=excluded.config_json, updated_us=excluded.updated_us")
      .bind(1, a.id)
      .bind(2, a.name)
      .bind(3, a.role)
      .bind(4, a.parentId)
      .bind(5, nonEmpty(a.model))
      .bind(6, std::string(toString(a.state)))
      .bind(7, a.configJson)
      .bind(8, a.createdUs)
      .bind(9, a.updatedUs)
      .run();
}

void AgentRepository::recordState(Database& db, const std::string& agentId, AgentState state, const std::string& reason,
                                  std::int64_t timeUs) {
  db.prepare("UPDATE agents SET state=?, updated_us=? WHERE id=?")
      .bind(1, std::string(toString(state)))
      .bind(2, timeUs)
      .bind(3, agentId)
      .run();
  db.prepare("INSERT INTO agent_state_history(agent_id, state, reason, time_us) VALUES(?,?,?,?)")
      .bind(1, agentId)
      .bind(2, std::string(toString(state)))
      .bind(3, reason)
      .bind(4, timeUs)
      .run();
}

void AgentRepository::saveTask(Database& db, const Task& t) {
  db.prepare(
        "INSERT INTO tasks(id, title, description, agent_id, status, priority, attempts, max_attempts, input_json, "
        "output_json, created_us, updated_us) VALUES(?,?,?,?,?,?,?,?,?,?,?,?) ON CONFLICT(id) DO UPDATE SET "
        "title=excluded.title, description=excluded.description, agent_id=excluded.agent_id, status=excluded.status, "
        "priority=excluded.priority, attempts=excluded.attempts, max_attempts=excluded.max_attempts, "
        "input_json=excluded.input_json, output_json=excluded.output_json, updated_us=excluded.updated_us")
      .bind(1, t.id)
      .bind(2, t.title)
      .bind(3, t.description)
      .bind(4, nonEmpty(t.assignee))
      .bind(5, std::string(toString(t.status)))
      .bind(6, std::int64_t{t.priority})
      .bind(7, std::int64_t{t.attempts})
      .bind(8, std::int64_t{t.maxAttempts})
      .bind(9, t.input.dump())
      .bind(10, t.output.dump())
      .bind(11, t.createdUs)
      .bind(12, t.updatedUs)
      .run();
  db.prepare("DELETE FROM task_dependencies WHERE task_id=?").bind(1, t.id).run();
  for (const auto& d : t.dependsOn) {
    db.prepare("INSERT INTO task_dependencies(task_id, depends_on) VALUES(?,?)").bind(1, t.id).bind(2, d).run();
  }
}

void AgentRepository::saveHandoff(Database& db, const HandoffRecord& h) {
  db.prepare(
        "INSERT INTO handoffs(id, from_agent, to_agent, task_id, prompt_json, status, created_us, decided_us) "
        "VALUES(?,?,?,?,?,?,?,?) ON CONFLICT(id) DO UPDATE SET to_agent=excluded.to_agent, "
        "prompt_json=excluded.prompt_json, status=excluded.status, decided_us=excluded.decided_us")
      .bind(1, h.id)
      .bind(2, nonEmpty(h.fromAgent))
      .bind(3, nonEmpty(h.toAgent))
      .bind(4, nonEmpty(h.taskId))
      .bind(5, h.promptJson)
      .bind(6, h.status)
      .bind(7, h.createdUs)
      .bind(8, h.decidedUs)
      .run();
}

void AgentRepository::appendMessage(Database& db, const AgentMessage& m, bool trusted) {
  db.prepare(
        "INSERT INTO agent_messages(id, from_agent, to_agent, topic, body_json, trust_level, time_us) "
        "VALUES(?,?,?,?,?,?,?)")
      .bind(1, m.id)
      .bind(2, nonEmpty(m.from))
      .bind(3, nonEmpty(m.to))
      .bind(4, std::string(toString(m.type)))
      .bind(5, m.toJson().dump())
      .bind(6, trusted ? "trusted" : "untrusted")
      .bind(7, m.timeUs)
      .run();
}

std::vector<AgentRecord> AgentRepository::agents(Database& db) {
  std::vector<AgentRecord> out;
  auto s = db.prepare(
      "SELECT id, name, role, parent_id, model, state, config_json, created_us, updated_us FROM agents "
      "ORDER BY created_us, id");
  while (s.step()) {
    AgentRecord a;
    a.id = s.text(0);
    a.name = s.text(1);
    a.role = s.text(2);
    a.parentId = s.optText(3);
    a.model = s.optText(4).value_or("");
    a.state = core::agents::agentStateFromString(s.text(5)).value_or(AgentState::Idle);
    a.configJson = s.text(6);
    a.createdUs = s.int64(7);
    a.updatedUs = s.int64(8);
    out.push_back(std::move(a));
  }
  return out;
}

std::vector<AgentStateRow> AgentRepository::history(Database& db, const std::string& agentId) {
  std::vector<AgentStateRow> out;
  auto s = db.prepare("SELECT state, reason, time_us FROM agent_state_history WHERE agent_id=? ORDER BY seq");
  s.bind(1, agentId);
  while (s.step()) {
    out.push_back(
        {agentId, core::agents::agentStateFromString(s.text(0)).value_or(AgentState::Idle), s.text(1), s.int64(2)});
  }
  return out;
}

std::vector<Task> AgentRepository::tasks(Database& db) {
  std::vector<Task> out;
  auto s = db.prepare(
      "SELECT id, title, description, agent_id, status, priority, attempts, max_attempts, input_json, output_json, "
      "created_us, updated_us FROM tasks ORDER BY created_us, rowid");
  while (s.step()) {
    Task t;
    t.id = s.text(0);
    t.title = s.text(1);
    t.description = s.text(2);
    t.assignee = s.optText(3).value_or("");
    t.status = core::agents::taskStatusFromString(s.text(4)).value_or(TaskStatus::Paused);
    t.priority = static_cast<int>(s.int64(5));
    t.attempts = static_cast<int>(s.int64(6));
    t.maxAttempts = static_cast<int>(s.int64(7));
    t.input = parseOr(s.text(8), json::object());
    t.output = parseOr(s.text(9), json::object());
    t.createdUs = s.int64(10);
    t.updatedUs = s.int64(11);
    auto d = db.prepare("SELECT depends_on FROM task_dependencies WHERE task_id=? ORDER BY depends_on");
    d.bind(1, t.id);
    while (d.step()) t.dependsOn.push_back(d.text(0));
    out.push_back(std::move(t));
  }
  return out;
}

namespace {

HandoffRecord handoffRow(Statement& s) {
  HandoffRecord h;
  h.id = s.text(0);
  h.fromAgent = s.optText(1).value_or("");
  h.toAgent = s.optText(2).value_or("");
  h.taskId = s.optText(3).value_or("");
  h.promptJson = s.text(4);
  h.status = s.text(5);
  h.createdUs = s.int64(6);
  h.decidedUs = s.optInt64(7);
  return h;
}

constexpr std::string_view kHandoffColumns =
    "SELECT id, from_agent, to_agent, task_id, prompt_json, status, created_us, decided_us FROM handoffs";

}  // namespace

std::vector<HandoffRecord> AgentRepository::handoffs(Database& db) {
  std::vector<HandoffRecord> out;
  auto s = db.prepare(std::string(kHandoffColumns) + " ORDER BY created_us, id");
  while (s.step()) out.push_back(handoffRow(s));
  return out;
}

std::optional<HandoffRecord> AgentRepository::handoff(Database& db, const std::string& id) {
  auto s = db.prepare(std::string(kHandoffColumns) + " WHERE id=?");
  s.bind(1, id);
  if (!s.step()) return std::nullopt;
  return handoffRow(s);
}

std::vector<AgentMessage> AgentRepository::messages(Database& db, const std::string& agentId) {
  std::vector<AgentMessage> out;
  auto s = agentId.empty()
               ? db.prepare("SELECT body_json FROM agent_messages ORDER BY seq")
               : db.prepare("SELECT body_json FROM agent_messages WHERE from_agent=?1 OR to_agent=?1 ORDER BY seq");
  if (!agentId.empty()) s.bind(1, agentId);
  while (s.step()) out.push_back(AgentMessage::fromJson(parseOr(s.text(0), json::object())));
  return out;
}

int AgentRepository::pauseUnfinished(Database& db, std::int64_t nowUs) {
  db.prepare("UPDATE tasks SET status='paused', updated_us=? WHERE status IN ('pending','running','blocked')")
      .bind(1, nowUs)
      .run();
  const int paused = db.changes();
  std::vector<std::string> working;
  auto s =
      db.prepare("SELECT id FROM agents WHERE state IN ('planning','running','waiting','blocked','needs_approval')");
  while (s.step()) working.push_back(s.text(0));
  for (const auto& id : working) {
    recordState(db, id, AgentState::Paused, "the app was restarted while the agent was active", nowUs);
  }
  return paused;
}

}  // namespace od::infra::db
