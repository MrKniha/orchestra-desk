#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "od/core/agents/Agents.hpp"
#include "od/core/agents/TaskGraph.hpp"
#include "od/infra/db/Database.hpp"

namespace od::infra::db {

// A project's agent (spec 9.2 table agents). `configJson` holds the approved handoff, the permissions, the budget and
// the depth, so a restarted app can show the agent and run it again on request.
struct AgentRecord {
  std::string id;
  std::string name;
  std::string role;
  std::optional<std::string> parentId;
  std::string model;
  core::agents::AgentState state = core::agents::AgentState::Idle;
  std::string configJson = "{}";
  std::int64_t createdUs = 0;
  std::int64_t updatedUs = 0;
};

struct AgentStateRow {
  std::string agentId;
  core::agents::AgentState state = core::agents::AgentState::Idle;
  std::string reason;
  std::int64_t timeUs = 0;
};

struct HandoffRecord {
  std::string id;
  std::string fromAgent;
  std::string toAgent;
  std::string taskId;
  std::string promptJson;
  std::string status;  // pending, approved, edited, rejected, auto
  std::int64_t createdUs = 0;
  std::optional<std::int64_t> decidedUs;
};

// Agents, tasks, handoffs and agent messages of one project (project.db, schema v4). Writes run on the project's
// writer thread inside its job savepoint, so these functions open no transaction of their own.
class AgentRepository {
 public:
  static void saveAgent(Database& db, const AgentRecord& a);
  // Updates agents.state and appends to agent_state_history.
  static void recordState(Database& db, const std::string& agentId, core::agents::AgentState state,
                          const std::string& reason, std::int64_t timeUs);
  static void saveTask(Database& db, const core::agents::Task& t);
  static void saveHandoff(Database& db, const HandoffRecord& h);
  static void appendMessage(Database& db, const core::agents::AgentMessage& m, bool trusted);

  [[nodiscard]] static std::vector<AgentRecord> agents(Database& db);
  [[nodiscard]] static std::vector<AgentStateRow> history(Database& db, const std::string& agentId);
  [[nodiscard]] static std::vector<core::agents::Task> tasks(Database& db);  // creation order
  [[nodiscard]] static std::vector<HandoffRecord> handoffs(Database& db);
  [[nodiscard]] static std::optional<HandoffRecord> handoff(Database& db, const std::string& id);
  // Messages to or from `agentId` (all when empty), oldest first.
  [[nodiscard]] static std::vector<core::agents::AgentMessage> messages(Database& db, const std::string& agentId = {});

  // Spec 9.5: after a restart, unfinished tasks and agents that were working become paused; nothing restarts on its
  // own. Returns how many tasks were paused.
  static int pauseUnfinished(Database& db, std::int64_t nowUs);
};

}  // namespace od::infra::db
