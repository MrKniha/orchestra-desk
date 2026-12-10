#include "AgentManager.hpp"

#include <algorithm>
#include <filesystem>
#include <stdexcept>

#include <QPointer>
#include <QTimer>

#include "od/core/tools/Untrusted.hpp"

namespace od::app {

using core::agents::AgentMessage;
using core::agents::AgentPermissions;
using core::agents::AgentState;
using core::agents::HandoffPrompt;
using core::agents::MessageType;
using core::agents::Task;
using core::agents::TaskStatus;
using core::events::ActivityEvent;
using core::events::EventStatus;
using core::events::EventType;
using nlohmann::json;
namespace p = core::providers;

namespace {

constexpr std::size_t kResultLimit = 16 * 1024;  // what a result message carries of an agent's final text

std::string cut(const std::string& s, std::size_t n) {
  return s.size() <= n ? s : s.substr(0, n) + "\n[…]";
}

std::string toolKey(const core::tools::ITool& t) {
  return t.source() + ":" + t.name();
}

}  // namespace

struct AgentManager::Agent {
  std::string id;
  std::string name;
  std::string role;
  std::string parentId;
  int depth = 1;
  AgentState state = AgentState::Idle;
  std::string model;
  HandoffPrompt handoff;
  std::string handoffId;
  core::agents::Budget budget;
  AgentPermissions perms;
  std::vector<std::string> tools;
  core::agents::Usage usage;
  std::int64_t createdUs = 0;
  std::string taskId;
  std::vector<AgentMessage> inbox;  // not yet shown to the model
  bool tainted = false;
  std::vector<StateEntry> history;
  std::string instructions;
  std::string lastError;

  // The running task, if any.
  bool active = false;
  std::uint64_t serial = 0;
  p::IModelProvider* provider = nullptr;
  p::StreamHandle handle = 0;
  bool streaming = false;
  bool runningTools = false;
  p::ModelRequest request;
  std::vector<p::ContentBlock> round;
  std::vector<p::ContentBlock> results;
  std::size_t nextTool = 0;
  std::string text;
  std::int64_t tokensBeforeRound = 0;
  std::int64_t runStartedMs = 0;
  std::vector<std::string> toolErrors;
  QTimer* wallTimer = nullptr;

  [[nodiscard]] json config() const {
    return {{"handoff", handoff.toJson()},
            {"handoff_id", handoffId},
            {"depth", depth},
            {"tools", tools},
            {"permissions", perms.toJson()},
            {"budget", budget.toJson()},
            {"usage",
             {{"tokens", usage.tokens},
              {"tool_calls", usage.toolCalls},
              {"wall_ms", usage.wallMs},
              {"output_bytes", usage.outputBytes}}},
            {"tainted", tainted},
            {"task_id", taskId}};
  }
};

struct AgentManager::Waiter {
  std::vector<std::string> ids;
  std::function<void(json)> done;
  QTimer* timer = nullptr;
  bool fired = false;
};

AgentManager::AgentManager(Deps deps, QObject* parent) : QObject(parent), deps_(std::move(deps)) {
  preview_ = core::agents::previewPolicyFromString(deps_.project.handoffPreview);
}

AgentManager::~AgentManager() {
  for (auto& [id, a] : agents_) {
    if (a->active) {
      if (a->streaming && a->provider != nullptr) a->provider->cancel(a->handle);
      a->active = false;
    }
    if (deps_.executor != nullptr) deps_.executor->clearAgentPolicies(id);
  }
  if (deps_.executor != nullptr) {
    const auto project = deps_.project.id;
    deps_.executor->cancelWhere([project](const core::tools::ToolContext& c) { return c.projectId == project; });
  }
}

void AgentManager::setProject(const core::projects::ProjectInfo& project) {
  deps_.project = project;
  preview_ = core::agents::previewPolicyFromString(project.handoffPreview);
  schedule();
}

std::string AgentManager::requester(const std::string& agentId) {
  return agentId.empty() || agentId == "chat" ? std::string(kOrchestrator) : agentId;
}

AgentManager::Agent* AgentManager::findAgent(const std::string& id) {
  const auto it = agents_.find(id);
  return it == agents_.end() ? nullptr : it->second.get();
}

const AgentManager::Agent* AgentManager::findAgent(const std::string& id) const {
  const auto it = agents_.find(id);
  return it == agents_.end() ? nullptr : it->second.get();
}

// ---- persistence and events ----

void AgentManager::publish(ActivityEvent e) {
  e.projectId = deps_.project.id;
  if (deps_.bus != nullptr) deps_.bus->publish(std::move(e));
}

void AgentManager::writeAudit(const std::string& actor, const std::string& action, const std::string& target,
                              const json& params, const std::string& result) {
  if (!deps_.audit) return;
  core::audit::AuditEntry e;
  e.projectId = deps_.project.id;
  e.timeUs = deps_.clock->wallTimeUs();
  e.actor = actor == kOrchestrator ? "agent:orchestrator" : actor == "user" ? "user" : "agent:" + actor;
  e.action = action;
  e.target = target;
  e.paramsJson = params.dump(-1, ' ', false, json::error_handler_t::replace);
  e.result = result;
  deps_.audit(std::move(e));
}

void AgentManager::persistAgent(const Agent& a) {
  if (!deps_.writer) return;
  infra::db::AgentRecord r;
  r.id = a.id;
  r.name = a.name;
  r.role = a.role;
  if (!a.parentId.empty()) r.parentId = a.parentId;
  r.model = a.model;
  r.state = a.state;
  r.configJson = a.config().dump(-1, ' ', false, json::error_handler_t::replace);
  r.createdUs = a.createdUs;
  r.updatedUs = deps_.clock->wallTimeUs();
  deps_.writer->post([r = std::move(r)](infra::db::Database& db) { infra::db::AgentRepository::saveAgent(db, r); });
}

void AgentManager::persistTask(const Task& t) {
  if (!deps_.writer) return;
  deps_.writer->post([t](infra::db::Database& db) { infra::db::AgentRepository::saveTask(db, t); });
}

void AgentManager::persistPlan() {
  if (!deps_.writer) return;
  json steps = json::array();
  for (const auto& s : plan_) steps.push_back({{"id", s.id}, {"text", s.text}, {"status", s.status}});
  deps_.writer->post([text = steps.dump()](infra::db::Database& db) {
    db.prepare(
          "INSERT INTO meta(key, value) VALUES('agents.plan', ?) ON CONFLICT(key) DO UPDATE SET value=excluded.value")
        .bind(1, text)
        .run();
  });
}

void AgentManager::setState(Agent& a, AgentState to, const std::string& reason) {
  if (a.state == to) return;
  if (!core::agents::canTransition(a.state, to)) {
    // A transition the state machine does not allow is a bug here; keep the agent consistent and say so.
    ActivityEvent e;
    e.agentId = a.id;
    e.type = EventType::Error;
    e.status = EventStatus::Error;
    e.summary = "Invalid agent state change " + std::string(toString(a.state)) + " -> " + std::string(toString(to));
    publish(std::move(e));
    if (a.state == AgentState::Cancelled) return;
  }
  const auto from = a.state;
  a.state = to;
  a.history.push_back({to, reason, deps_.clock->wallTimeUs()});
  if (to == AgentState::Error || to == AgentState::Blocked) a.lastError = reason;
  ActivityEvent e;
  e.agentId = a.id;
  if (!a.taskId.empty()) e.taskId = a.taskId;
  e.type = EventType::AgentStateChange;
  e.status = to == AgentState::Error       ? EventStatus::Error
             : to == AgentState::Cancelled ? EventStatus::Cancelled
                                           : EventStatus::Ok;
  e.summary = a.name + ": " + std::string(toString(to)) + (reason.empty() ? "" : " (" + reason + ")");
  e.inputJson = json{{"from", toString(from)}, {"to", toString(to)}, {"reason", reason}}.dump();
  publish(std::move(e));
  if (deps_.writer) {
    deps_.writer->post([id = a.id, to, reason, now = deps_.clock->wallTimeUs()](infra::db::Database& db) {
      infra::db::AgentRepository::recordState(db, id, to, reason, now);
    });
  }
  persistAgent(a);
  emit agentChanged(QString::fromStdString(a.id));
  checkWaiters();
}

void AgentManager::setTaskStatus(Task& t, TaskStatus to, const std::string& reason) {
  if (to == TaskStatus::Pending) {
    graph_.setStatus(t.id, to);  // a new place in the queue
  } else {
    t.status = to;
  }
  t.updatedUs = deps_.clock->wallTimeUs();
  if (core::agents::isFinished(to) || to == TaskStatus::Paused || to == TaskStatus::Blocked) {
    if (const auto it = taskTimers_.find(t.id); it != taskTimers_.end()) {
      it->second->deleteLater();
      taskTimers_.erase(it);
    }
  }
  ActivityEvent e;
  e.taskId = t.id;
  if (!t.assignee.empty()) e.agentId = t.assignee;
  e.type = EventType::Plan;
  e.status = to == TaskStatus::Failed      ? EventStatus::Error
             : to == TaskStatus::Cancelled ? EventStatus::Cancelled
             : to == TaskStatus::Running   ? EventStatus::Running
             : to == TaskStatus::Done      ? EventStatus::Ok
                                           : EventStatus::Pending;
  e.summary = "Task \"" + t.title + "\": " + std::string(toString(to)) + (reason.empty() ? "" : " (" + reason + ")");
  e.outputJson = json{{"task", t.id}, {"status", toString(to)}, {"attempts", t.attempts}, {"reason", reason}}.dump();
  publish(std::move(e));
  persistTask(t);
  emit taskChanged(QString::fromStdString(t.id));
  checkWaiters();
}

// ---- plan ----

std::vector<AgentManager::PlanStep> AgentManager::createPlan(const std::vector<std::string>& steps,
                                                             const std::string& by) {
  plan_.clear();
  int n = 0;
  for (const auto& s : steps) {
    plan_.push_back({std::to_string(++n), s, "pending"});
  }
  ActivityEvent e;
  e.type = EventType::Plan;
  e.status = EventStatus::Ok;
  e.summary = "Plan with " + std::to_string(plan_.size()) + " steps";
  json j = json::array();
  for (const auto& s : plan_) j.push_back({{"id", s.id}, {"text", s.text}, {"status", s.status}});
  e.outputJson = json{{"steps", j}, {"by", requester(by)}}.dump();
  publish(std::move(e));
  persistPlan();
  emit planChanged();
  return plan_;
}

std::string AgentManager::updatePlanStep(const std::string& stepId, const std::string& status, const std::string& by) {
  static const std::set<std::string> kStatuses{"pending", "running", "done", "skipped", "failed"};
  if (!kStatuses.contains(status)) return "status must be one of pending, running, done, skipped, failed";
  const auto it = std::find_if(plan_.begin(), plan_.end(), [&](const PlanStep& s) { return s.id == stepId; });
  if (it == plan_.end()) return "no plan step " + stepId;
  it->status = status;
  ActivityEvent e;
  e.type = EventType::Plan;
  e.status = status == "failed" ? EventStatus::Error : status == "done" ? EventStatus::Ok : EventStatus::Running;
  e.summary = "Plan step " + stepId + ": " + status;
  e.outputJson = json{{"step", stepId}, {"status", status}, {"by", requester(by)}}.dump();
  publish(std::move(e));
  persistPlan();
  emit planChanged();
  return {};
}

// ---- tasks ----

std::string AgentManager::createTask(NewTask n, const std::string& by) {
  if (n.title.empty()) throw std::invalid_argument("a task needs a title");
  if (!n.assignee.empty() && findAgent(n.assignee) == nullptr) {
    throw std::invalid_argument("unknown agent: " + n.assignee);
  }
  Task t;
  t.id = deps_.ids->next();
  t.title = std::move(n.title);
  t.description = std::move(n.description);
  t.priority = n.priority;
  t.dependsOn = std::move(n.dependsOn);
  t.assignee = std::move(n.assignee);
  t.input = n.input.is_null() ? json::object() : std::move(n.input);
  t.maxAttempts = std::clamp(n.maxAttempts.value_or(deps_.retry.maxAttempts), 1, 10);
  t.createdUs = t.updatedUs = deps_.clock->wallTimeUs();
  graph_.add(t);  // throws on unknown dependencies, cycles and bad priorities
  Task& stored = *graph_.find(t.id);
  ActivityEvent e;
  e.taskId = stored.id;
  e.type = EventType::Plan;
  e.status = EventStatus::Pending;
  e.summary = "Task created: " + stored.title;
  e.inputJson = json{{"title", stored.title},
                     {"priority", stored.priority},
                     {"depends_on", stored.dependsOn},
                     {"assignee", stored.assignee},
                     {"by", requester(by)}}
                    .dump();
  publish(std::move(e));
  persistTask(stored);
  emit taskChanged(QString::fromStdString(stored.id));
  schedule();
  return stored.id;
}

std::string AgentManager::updateTask(const std::string& id, const json& changes, const std::string& by) {
  Task* t = graph_.find(id);
  if (t == nullptr) return "unknown task: " + id;
  if (!changes.is_object()) return "changes must be an object";
  try {
    if (changes.contains("depends_on")) {
      graph_.setDependencies(id, changes["depends_on"].get<std::vector<std::string>>());
    }
    if (changes.contains("assignee")) {
      const auto who = changes["assignee"].get<std::string>();
      if (!who.empty() && findAgent(who) == nullptr) return "unknown agent: " + who;
      if (t->status == TaskStatus::Running) return "the task is running; cancel it first";
      t->assignee = who;
    }
    if (changes.contains("title")) t->title = changes["title"].get<std::string>();
    if (changes.contains("description")) t->description = changes["description"].get<std::string>();
    if (changes.contains("priority")) {
      const int prio = changes["priority"].get<int>();
      if (prio < 0 || prio > 3) return "priority must be 0..3";
      t->priority = prio;
    }
    if (changes.contains("output")) t->output = changes["output"];
  } catch (const std::exception& ex) {
    return std::string("invalid change: ") + ex.what();
  }
  if (changes.contains("status")) {
    const auto status = changes.value("status", "");
    if (status == "done") {
      if (t->status == TaskStatus::Running) return "the task is running; an agent owns it";
      setTaskStatus(*t, TaskStatus::Done, "marked done by " + requester(by));
    } else if (status == "cancelled") {
      return cancelTask(id, by);
    } else {
      return "status can only be set to done or cancelled; use task.retry to run it again";
    }
  } else {
    t->updatedUs = deps_.clock->wallTimeUs();
    persistTask(*t);
    emit taskChanged(QString::fromStdString(id));
  }
  schedule();
  return {};
}

std::string AgentManager::cancelTask(const std::string& id, const std::string& by) {
  Task* t = graph_.find(id);
  if (t == nullptr) return "unknown task: " + id;
  if (core::agents::isFinished(t->status)) return {};
  if (t->status == TaskStatus::Running) {
    if (Agent* a = findAgent(t->assignee); a != nullptr && a->taskId == id) {
      stopRun(*a);
      setState(*a, AgentState::Idle, "its task was cancelled");
    }
  }
  setTaskStatus(*t, TaskStatus::Cancelled, "cancelled by " + requester(by));
  writeAudit(requester(by), "task_cancel", id, json::object(), "ok");
  schedule();
  return {};
}

std::string AgentManager::retryTask(const std::string& id, const std::optional<json>& revisedInput,
                                    const std::string& by) {
  Task* t = graph_.find(id);
  if (t == nullptr) return "unknown task: " + id;
  if (t->status == TaskStatus::Running || t->status == TaskStatus::Pending) return "the task is already queued";
  if (t->status == TaskStatus::Done) return "the task is done";
  if (t->attempts >= t->maxAttempts) {
    // Spec 9.3 point 6: escalate instead of retrying forever.
    ActivityEvent e;
    e.taskId = id;
    e.type = EventType::Error;
    e.status = EventStatus::Error;
    e.summary = "Task \"" + t->title + "\" used all " + std::to_string(t->maxAttempts) + " attempts; needs the user";
    publish(std::move(e));
    writeAudit(requester(by), "task_retry", id, json::object(), "refused: attempts exhausted");
    return "attempts exhausted (" + std::to_string(t->attempts) + " of " + std::to_string(t->maxAttempts) +
           "); ask the user (user.ask) how to continue";
  }
  Agent* a = findAgent(t->assignee);
  if (a != nullptr && a->state == AgentState::Cancelled) {
    return "its agent was cancelled; assign the task to another agent first (task.update)";
  }
  if (revisedInput) t->input = *revisedInput;
  t->notBeforeMs = 0;
  if (a != nullptr && (a->state == AgentState::Blocked || a->state == AgentState::Paused)) {
    setState(*a, AgentState::Idle, "its task is retried");
  }
  setTaskStatus(*t, TaskStatus::Pending, revisedInput ? "retry with a revised input" : "retry");
  writeAudit(requester(by), "task_retry", id, json{{"revised_input", revisedInput.has_value()}}, "ok");
  schedule();
  return {};
}

// ---- handoffs and agents ----

AgentPermissions AgentManager::permissionsOf(const std::string& who) const {
  if (const Agent* a = findAgent(who)) return a->perms;
  return AgentPermissions::all();
}

std::vector<std::string> AgentManager::toolsOf(const std::string& who) const {
  if (const Agent* a = findAgent(who)) return a->tools;
  return {"*"};
}

int AgentManager::depthOf(const std::string& who) const {
  if (const Agent* a = findAgent(who)) return a->depth;
  return 0;
}

std::vector<std::string> AgentManager::descendants(const std::string& agentId) const {
  std::vector<std::string> out;
  std::vector<std::string> todo{agentId};
  while (!todo.empty()) {
    const auto cur = todo.back();
    todo.pop_back();
    for (const auto& id : agentOrder_) {
      const Agent* a = findAgent(id);
      if (a != nullptr && a->parentId == cur) {
        out.push_back(id);
        todo.push_back(id);
      }
    }
  }
  return out;
}

std::size_t AgentManager::activeAgents() const {
  return static_cast<std::size_t>(std::count_if(
      agents_.begin(), agents_.end(), [](const auto& kv) { return !core::agents::isTerminal(kv.second->state); }));
}

std::string AgentManager::createHandoff(HandoffPrompt h, const std::string& byRaw) {
  const std::string by = requester(byRaw);
  h.id = deps_.ids->next();
  h.createdUs = deps_.clock->wallTimeUs();
  h.fromAgent = by;
  if (h.toAgent.empty()) h.toAgent = "new";
  if (const auto missing = h.problems(); !missing.empty()) {
    std::string list;
    for (const auto& m : missing) list += (list.empty() ? "" : ", ") + m;
    throw std::invalid_argument("the handoff is missing required fields: " + list);
  }
  if (const auto why = core::agents::notSubset(h.permissions, permissionsOf(by)); !why.empty()) {
    throw std::invalid_argument("the handoff cannot grant more than its sender holds: " + why);
  }
  const auto senderTools = toolsOf(by);
  const bool anyTool = std::find(senderTools.begin(), senderTools.end(), "*") != senderTools.end();
  for (const auto& name : h.tools) {
    const auto* tool = deps_.registry != nullptr ? deps_.registry->find(name) : nullptr;
    const bool source = name.starts_with("mcp:") || name.starts_with("skill:");
    if (tool == nullptr && !source) throw std::invalid_argument("unknown tool: " + name);
    if (!anyTool && std::find(senderTools.begin(), senderTools.end(), name) == senderTools.end()) {
      throw std::invalid_argument("the sender may not hand out tool " + name);
    }
  }
  const auto& lim = deps_.project.limits;
  core::agents::Budget cap;
  cap.maxTokens = lim.maxTokensPerAgent;
  cap.maxToolCalls = lim.maxToolCallsPerAgent;
  cap.maxWallMs = std::int64_t{lim.maxAgentMinutes} * 60 * 1000;
  cap.maxOutputBytes = 0;
  h.budget = h.budget.capped(cap);
  if (const Agent* sender = findAgent(by)) h.budget = h.budget.capped(sender->budget);
  if (!h.taskId.empty() && graph_.find(h.taskId) == nullptr) throw std::invalid_argument("unknown task: " + h.taskId);

  const std::string rendered = h.render();
  handoffs_[h.id] = h;
  handoffStatus_[h.id] = "created";
  if (deps_.writer) {
    infra::db::HandoffRecord r{h.id, h.fromAgent, h.toAgent, h.taskId, h.toJson().dump(), "created", h.createdUs, {}};
    deps_.writer->post([r](infra::db::Database& db) { infra::db::AgentRepository::saveHandoff(db, r); });
  }
  ActivityEvent e;
  if (by != kOrchestrator) e.agentId = by;
  if (!h.taskId.empty()) e.taskId = h.taskId;
  e.type = EventType::Handoff;
  e.status = EventStatus::Pending;
  e.summary = "Handoff for \"" + h.role + "\" created";
  e.inputJson = h.toJson().dump();
  e.outputJson =
      json{{"handoff_id", h.id}, {"sha256", core::agents::sha256Hex(rendered)}, {"rendered", rendered}}.dump();
  publish(std::move(e));
  writeAudit(by, "handoff_create", h.id, json{{"sha256", core::agents::sha256Hex(rendered)}, {"role", h.role}}, "ok");
  return h.id;
}

std::optional<HandoffPrompt> AgentManager::handoff(const std::string& id) const {
  const auto it = handoffs_.find(id);
  return it == handoffs_.end() ? std::nullopt : std::optional<HandoffPrompt>(it->second);
}

void AgentManager::installPolicies(const Agent& a) {
  if (deps_.executor == nullptr) return;
  std::vector<std::string> roots;
  for (const auto& r : deps_.tools.roots) roots.push_back(r.generic_string());
  std::vector<core::permissions::Policy> chain;
  for (const Agent* cur = &a; cur != nullptr; cur = findAgent(cur->parentId)) {
    chain.push_back(core::agents::agentPolicy(cur->perms, cur->id, roots));
  }
  deps_.executor->setAgentPolicies(a.id, std::move(chain));
}

void AgentManager::spawn(const std::string& handoffId, const std::string& byRaw, const std::string& name,
                         const std::string& model, std::function<void(std::string, std::string)> done) {
  const std::string by = requester(byRaw);
  const auto it = handoffs_.find(handoffId);
  if (it == handoffs_.end()) {
    done({}, "unknown handoff: " + handoffId);
    return;
  }
  const HandoffPrompt& h = it->second;
  if (h.fromAgent != by) {
    done({}, "only the agent that created a handoff can spawn from it");
    return;
  }
  if (handoffStatus_[handoffId] != "created") {
    done({}, "this handoff was already used");
    return;
  }
  if (halted_) {
    done({}, "the kill switch stopped this project; the user must resume it first");
    return;
  }
  const auto& lim = deps_.project.limits;
  const int depth = depthOf(by) + 1;
  if (depth > lim.maxAgentDepth) {
    done({}, "agent depth limit reached (" + std::to_string(lim.maxAgentDepth) + ")");
    return;
  }
  if (by != kOrchestrator) {
    const auto tools = toolsOf(by);
    if (std::find(tools.begin(), tools.end(), "agent.spawn") == tools.end()) {
      done({}, "this agent was not allowed to start subagents");
      return;
    }
  }
  if (activeAgents() >= static_cast<std::size_t>(lim.maxAgents)) {
    ActivityEvent e;
    if (by != kOrchestrator) e.agentId = by;
    e.type = EventType::Error;
    e.status = EventStatus::Error;
    e.summary = "Agent limit reached (" + std::to_string(lim.maxAgents) + "); no new agent started";
    publish(std::move(e));
    done({}, "agent limit reached (" + std::to_string(lim.maxAgents) +
                 " active agents); wait for agents to finish or cancel some");
    return;
  }

  auto agent = std::make_unique<Agent>();
  Agent& a = *agent;
  a.id = deps_.ids->next();
  a.role = h.role;
  a.name = name.empty() ? h.role : name;
  a.parentId = by == kOrchestrator ? std::string() : by;
  a.depth = depth;
  a.model = !model.empty()           ? model
            : !h.targetModel.empty() ? h.targetModel
            : deps_.defaultModel     ? deps_.defaultModel()
                                     : std::string();
  a.handoff = h;
  a.handoffId = handoffId;
  a.budget = h.budget;
  a.perms = h.permissions;
  a.tools = h.tools;
  a.createdUs = deps_.clock->wallTimeUs();
  a.history.push_back({a.state, "created by " + requester(by), a.createdUs});
  agents_[a.id] = std::move(agent);
  agentOrder_.push_back(a.id);
  persistAgent(a);
  if (deps_.writer) {
    deps_.writer->post([id = a.id, now = a.createdUs](infra::db::Database& db) {
      infra::db::AgentRepository::recordState(db, id, AgentState::Idle, "created", now);
    });
  }
  // Mark the handoff as taken right away, so a second spawn cannot race the preview.
  handoffStatus_[handoffId] = "pending";

  const bool spawnsMore = std::find(h.tools.begin(), h.tools.end(), "agent.spawn") != h.tools.end() ||
                          std::find(h.tools.begin(), h.tools.end(), "handoff.create") != h.tools.end();
  if (!core::agents::needsPreview(preview_, h) && !spawnsMore) {
    startAgent(a, "auto", std::move(done));
    return;
  }
  setState(a, AgentState::NeedsApproval, "handoff preview");
  if (approver_ == nullptr) {
    handoffStatus_[handoffId] = "rejected";
    cancelAgent(a, "no one can approve the handoff preview");
    done({}, "the handoff needs the user's approval and no one can approve it");
    return;
  }
  pendingReviews_.insert(handoffId);
  QPointer<AgentManager> self(this);
  const std::string agentId = a.id;
  approver_->review(h, h.render(), [self, handoffId, agentId, done = std::move(done)](HandoffDecision d) mutable {
    if (!self || !self->pendingReviews_.erase(handoffId)) {
      return;  // killed or already answered
    }
    Agent* ag = self->findAgent(agentId);
    if (ag == nullptr || ag->state == AgentState::Cancelled) {
      done({}, "the agent was cancelled before the handoff was approved");
      return;
    }
    if (d.kind == HandoffDecision::Kind::Edit) {
      HandoffPrompt edited = d.edited;
      const HandoffPrompt& original = self->handoffs_[handoffId];
      edited.id = original.id;
      edited.fromAgent = original.fromAgent;
      edited.createdUs = original.createdUs;
      std::string why;
      if (const auto missing = edited.problems(); !missing.empty()) {
        why = "the edited handoff misses " + missing.front();
      } else {
        why = core::agents::notSubset(edited.permissions, self->permissionsOf(original.fromAgent));
      }
      if (!why.empty()) {
        d.kind = HandoffDecision::Kind::Reject;
      } else {
        self->writeAudit("user", "handoff_edit", handoffId,
                         json{{"before", core::agents::sha256Hex(original.render())},
                              {"after", core::agents::sha256Hex(edited.render())}},
                         "ok");
        self->handoffs_[handoffId] = edited;
        ag->handoff = edited;
        ag->role = edited.role;
        ag->perms = edited.permissions;
        ag->tools = edited.tools;
        ag->budget = edited.budget;
        self->startAgent(*ag, "edited", std::move(done));
        return;
      }
    }
    if (d.kind == HandoffDecision::Kind::Approve) {
      self->startAgent(*ag, "approved", std::move(done));
      return;
    }
    self->handoffStatus_[handoffId] = "rejected";
    if (self->deps_.writer) {
      const auto& hh = self->handoffs_[handoffId];
      infra::db::HandoffRecord r{hh.id,
                                 hh.fromAgent,
                                 agentId,
                                 hh.taskId,
                                 hh.toJson().dump(),
                                 "rejected",
                                 hh.createdUs,
                                 self->deps_.clock->wallTimeUs()};
      self->deps_.writer->post([r](infra::db::Database& db) { infra::db::AgentRepository::saveHandoff(db, r); });
    }
    self->writeAudit("user", "handoff", handoffId, json::object(), "rejected");
    self->cancelAgent(*ag, "the user rejected the handoff");
    done({}, "the user rejected the handoff");
  });
}

void AgentManager::startAgent(Agent& a, const std::string& status, std::function<void(std::string, std::string)> done) {
  const HandoffPrompt& h = handoffs_[a.handoffId];
  handoffStatus_[a.handoffId] = status;
  const std::string rendered = h.render();
  const std::string sha = core::agents::sha256Hex(rendered);
  if (deps_.writer) {
    infra::db::HandoffRecord r{
        h.id, h.fromAgent, a.id, h.taskId, h.toJson().dump(), status, h.createdUs, deps_.clock->wallTimeUs()};
    deps_.writer->post([r](infra::db::Database& db) { infra::db::AgentRepository::saveHandoff(db, r); });
  }
  ActivityEvent e;
  e.agentId = a.id;
  if (!h.taskId.empty()) e.taskId = h.taskId;
  e.type = EventType::Handoff;
  e.status = EventStatus::Ok;
  e.summary = "Handoff to " + a.name + " (" + status + ")";
  e.outputJson = json{{"handoff_id", h.id}, {"sha256", sha}, {"status", status}, {"agent", a.id}}.dump();
  publish(std::move(e));
  writeAudit(h.fromAgent, "handoff", h.id, json{{"sha256", sha}, {"to", a.id}, {"role", a.role}}, status);
  installPolicies(a);
  if (a.state == AgentState::NeedsApproval) setState(a, AgentState::Idle, "handoff " + status);
  persistAgent(a);
  if (!h.taskId.empty()) {
    if (Task* t = graph_.find(h.taskId); t != nullptr && t->status != TaskStatus::Running) {
      t->assignee = a.id;
      persistTask(*t);
      emit taskChanged(QString::fromStdString(t->id));
    }
  }
  emit agentChanged(QString::fromStdString(a.id));
  done(a.id, {});
  schedule();
}

// ---- messages ----

void AgentManager::deliver(const AgentMessage& m, bool trusted) {
  messages_.push_back(m);
  if (deps_.writer) {
    deps_.writer->post(
        [m, trusted](infra::db::Database& db) { infra::db::AgentRepository::appendMessage(db, m, trusted); });
  }
  ActivityEvent e;
  if (findAgent(m.from) != nullptr) e.agentId = m.from;
  if (!m.taskId.empty()) e.taskId = m.taskId;
  e.type = EventType::Message;
  e.status = EventStatus::Ok;
  e.trustLevel = trusted ? core::events::TrustLevel::Trusted : core::events::TrustLevel::Untrusted;
  e.summary = m.from + " -> " + m.to + ": " + std::string(toString(m.type));
  e.outputJson = m.toJson().dump(-1, ' ', false, json::error_handler_t::replace);
  publish(std::move(e));
  if (Agent* to = findAgent(m.to)) {
    to->inbox.push_back(m);
    if (!trusted) to->tainted = true;
  }
  emit messagePosted(QString::fromStdString(m.from), QString::fromStdString(m.to));
  checkWaiters();
}

std::string AgentManager::sendMessage(const std::string& fromRaw, const std::string& toRaw, MessageType type,
                                      const std::string& content, const std::vector<std::string>& attachments) {
  const std::string from = requester(fromRaw);
  const std::string to = requester(toRaw);
  if (to != kOrchestrator && findAgent(to) == nullptr) return "unknown agent: " + to;
  if (to == from) return "an agent cannot message itself";
  AgentMessage m;
  m.id = deps_.ids->next();
  m.from = from;
  m.to = to;
  m.type = type;
  m.content = content;
  m.attachments = attachments;
  if (const Agent* sender = findAgent(from)) m.taskId = sender->taskId;
  m.timeUs = deps_.clock->wallTimeUs();
  // Only the orchestrator (the user's assistant) is trusted; agents' messages are data (spec 10.3).
  deliver(m, from == kOrchestrator);
  if (type == MessageType::Cancel) {
    Agent* target = findAgent(to);
    if (target != nullptr && (from == kOrchestrator || target->parentId == from)) {
      cancelAgent(*target, "cancelled by " + from);
    }
  }
  return {};
}

void AgentManager::escalate(const std::string& to, const std::string& from, const std::string& taskId,
                            const std::string& text) {
  AgentMessage m;
  m.id = deps_.ids->next();
  m.from = from;
  m.to = to.empty() ? std::string(kOrchestrator) : to;
  m.type = MessageType::Question;
  m.content = text;
  m.taskId = taskId;
  m.timeUs = deps_.clock->wallTimeUs();
  ActivityEvent e;
  if (findAgent(from) != nullptr) e.agentId = from;
  if (!taskId.empty()) e.taskId = taskId;
  e.type = EventType::Error;
  e.status = EventStatus::Error;
  e.summary = "Escalation: " + cut(text, 200);
  publish(std::move(e));
  deliver(m, false);
}

std::vector<AgentMessage> AgentManager::messagesFor(const std::string& agentId) const {
  std::vector<AgentMessage> out;
  for (const auto& m : messages_) {
    if (m.to == agentId || m.from == agentId) out.push_back(m);
  }
  return out;
}

// ---- waiting ----

bool AgentManager::settled(const std::string& id) const {
  if (const Task* t = graph_.find(id)) {
    return core::agents::isFinished(t->status) || t->status == TaskStatus::Blocked || t->status == TaskStatus::Paused;
  }
  if (const Agent* a = findAgent(id)) {
    return a->state != AgentState::Running && a->state != AgentState::Planning && a->state != AgentState::Waiting &&
           a->state != AgentState::NeedsApproval && !a->active && (a->state != AgentState::Idle || [&] {
             const auto all = graph_.all();
             return std::none_of(all.begin(), all.end(), [&](const Task* t) {
               return t->assignee == a->id && t->status == TaskStatus::Pending;
             });
           }());
  }
  return true;
}

json AgentManager::statusOf(const std::string& id) const {
  if (const Task* t = graph_.find(id)) {
    json j{{"id", t->id},
           {"kind", "task"},
           {"title", t->title},
           {"status", toString(t->status)},
           {"attempts", t->attempts},
           {"assignee", t->assignee}};
    if (t->output.contains("text")) j["result"] = cut(t->output.value("text", ""), 2000);
    if (t->output.contains("error")) j["error"] = t->output["error"];
    return j;
  }
  if (const Agent* a = findAgent(id)) {
    return {{"id", a->id}, {"kind", "agent"}, {"name", a->name}, {"state", toString(a->state)}, {"task", a->taskId}};
  }
  return {{"id", id}, {"kind", "unknown"}};
}

void AgentManager::wait(const std::vector<std::string>& ids, std::int64_t timeoutMs, std::function<void(json)> done) {
  auto w = std::make_unique<Waiter>();
  w->ids = ids;
  w->done = std::move(done);
  if (timeoutMs > 0) {
    w->timer = new QTimer(this);
    w->timer->setSingleShot(true);
    Waiter* raw = w.get();
    connect(w->timer, &QTimer::timeout, this, [this, raw] {
      if (raw->fired) return;
      raw->fired = true;
      json items = json::array();
      for (const auto& id : raw->ids) items.push_back(statusOf(id));
      auto done2 = std::move(raw->done);
      done2(json{{"timed_out", true}, {"items", items}});
      checkWaiters();  // removes it
    });
    w->timer->start(static_cast<int>(std::min<std::int64_t>(timeoutMs, 24LL * 3600 * 1000)));
  }
  waiters_.push_back(std::move(w));
  checkWaiters();
}

void AgentManager::checkWaiters() {
  std::vector<std::function<void()>> calls;
  for (auto& w : waiters_) {
    if (w->fired) continue;
    if (std::all_of(w->ids.begin(), w->ids.end(), [this](const std::string& id) { return settled(id); })) {
      w->fired = true;
      json items = json::array();
      for (const auto& id : w->ids) items.push_back(statusOf(id));
      calls.emplace_back([done = std::move(w->done), items] { done(json{{"timed_out", false}, {"items", items}}); });
    }
  }
  std::erase_if(waiters_, [](const std::unique_ptr<Waiter>& w) {
    if (w->fired && w->timer != nullptr) w->timer->deleteLater();
    return w->fired;
  });
  for (auto& c : calls) c();
}

json AgentManager::collect(const std::vector<std::string>& taskIds) {
  json tasks = json::array();
  for (const auto& id : taskIds) {
    const Task* t = graph_.find(id);
    if (t == nullptr) {
      tasks.push_back({{"id", id}, {"error", "unknown task"}});
      continue;
    }
    json j{{"id", t->id},
           {"title", t->title},
           {"status", toString(t->status)},
           {"assignee", t->assignee},
           {"attempts", t->attempts},
           {"output", t->output}};
    tasks.push_back(std::move(j));
  }
  json inbox = json::array();
  for (; orchestratorRead_ < messages_.size(); ++orchestratorRead_) {
    const auto& m = messages_[orchestratorRead_];
    if (m.to == kOrchestrator) {
      const Agent* from = findAgent(m.from);
      inbox.push_back({{"from", m.from},
                       {"type", toString(m.type)},
                       {"task", m.taskId},
                       {"text", core::agents::renderForRecipient(m, from != nullptr ? from->name : m.from)}});
    }
  }
  return {{"tasks", tasks}, {"messages", inbox}};
}

void AgentManager::askUser(const std::string& question, const std::vector<std::string>& options,
                           std::function<void(std::string)> done) {
  if (asker_ == nullptr) {
    done({});
    return;
  }
  const std::string id = deps_.ids->next();
  pendingQuestions_.insert(id);
  ActivityEvent e;
  e.type = EventType::Message;
  e.status = EventStatus::AwaitingApproval;
  e.summary = "Question for the user: " + cut(question, 200);
  e.inputJson = json{{"question", question}, {"options", options}, {"id", id}}.dump();
  publish(std::move(e));
  QPointer<AgentManager> self(this);
  asker_->ask(id, question, options, [self, id, done = std::move(done)](std::string answer) {
    if (!self || !self->pendingQuestions_.erase(id)) return;
    self->writeAudit("user", "user_answer", id, json::object(), answer.empty() ? "no answer" : "answered");
    done(std::move(answer));
  });
}

// ---- pause, resume, cancel, kill ----

std::string AgentManager::pause(const std::string& agentId, const std::string& by) {
  Agent* a = findAgent(agentId);
  if (a == nullptr) return "unknown agent: " + agentId;
  if (core::agents::isTerminal(a->state) || a->state == AgentState::Paused) return "the agent is not active";
  const bool wasActive = a->active;
  stopRun(*a);
  if (wasActive) {
    if (Task* t = graph_.find(a->taskId); t != nullptr && t->status == TaskStatus::Running) {
      setTaskStatus(*t, TaskStatus::Paused, "agent paused");
    }
  }
  setState(*a, AgentState::Paused, "paused by " + requester(by));
  writeAudit(requester(by), "agent_pause", agentId, json::object(), "ok");
  schedule();
  return {};
}

std::string AgentManager::resume(const std::string& agentId, const std::string& by) {
  Agent* a = findAgent(agentId);
  if (a == nullptr) return "unknown agent: " + agentId;
  if (a->state != AgentState::Paused) return "the agent is not paused";
  if (halted_) return "the kill switch stopped this project; resume the project first";
  setState(*a, AgentState::Idle, "resumed by " + requester(by));
  for (const Task* ct : graph_.all()) {
    if (ct->assignee == agentId && ct->status == TaskStatus::Paused) {
      Task* t = graph_.find(ct->id);
      freeStarts_.insert(t->id);
      setTaskStatus(*t, TaskStatus::Pending, "resumed");
    }
  }
  writeAudit(requester(by), "agent_resume", agentId, json::object(), "ok");
  schedule();
  return {};
}

void AgentManager::cancelAgent(Agent& a, const std::string& reason) {
  if (a.state == AgentState::Cancelled) return;
  stopRun(a);
  if (pendingReviews_.erase(a.handoffId) > 0 && approver_ != nullptr) {
    approver_->cancel(a.handoffId);
  }
  if (deps_.executor != nullptr) {
    const auto id = a.id;
    deps_.executor->cancelWhere([id](const core::tools::ToolContext& c) { return c.agentId == id; });
  }
  setState(a, AgentState::Cancelled, reason);
  for (const Task* ct : graph_.all()) {
    if (ct->assignee == a.id && !core::agents::isFinished(ct->status)) {
      setTaskStatus(*graph_.find(ct->id), TaskStatus::Cancelled, reason);
    }
  }
}

std::string AgentManager::cancel(const std::string& agentId, const std::string& by) {
  Agent* a = findAgent(agentId);
  if (a == nullptr) return "unknown agent: " + agentId;
  const std::string who = requester(by);
  if (who != kOrchestrator && who != "user" && a->parentId != who) return "only its parent can cancel an agent";
  cancelAgent(*a, "cancelled by " + who);
  writeAudit(who, "agent_cancel", agentId, json::object(), "ok");
  schedule();
  return {};
}

void AgentManager::killProject(const std::string& by) {
  halted_ = true;
  std::size_t agents = 0;
  for (const auto& id : agentOrder_) {
    Agent* a = findAgent(id);
    if (a != nullptr && a->state != AgentState::Cancelled && a->state != AgentState::Done) {
      ++agents;
      cancelAgent(*a, "kill switch");
    }
  }
  for (const Task* ct : graph_.all()) {
    if (!core::agents::isFinished(ct->status)) {
      setTaskStatus(*graph_.find(ct->id), TaskStatus::Cancelled, "kill switch");
    }
  }
  if (deps_.executor != nullptr) {
    const auto project = deps_.project.id;
    deps_.executor->cancelWhere([project](const core::tools::ToolContext& c) { return c.projectId == project; });
  }
  for (const auto& id : std::set<std::string>(pendingReviews_)) {
    pendingReviews_.erase(id);
    if (approver_ != nullptr) approver_->cancel(id);
  }
  for (const auto& id : std::set<std::string>(pendingQuestions_)) {
    pendingQuestions_.erase(id);
    if (asker_ != nullptr) asker_->cancel(id);
  }
  for (auto& w : waiters_) {
    if (w->fired) continue;
    w->fired = true;
    auto done = std::move(w->done);
    done(json{{"cancelled", true}, {"reason", "kill switch"}});
  }
  checkWaiters();
  ActivityEvent e;
  e.type = EventType::KillSwitch;
  e.status = EventStatus::Ok;
  e.summary = "Kill switch: project stopped";
  e.outputJson = json{{"scope", "project"}, {"agents_cancelled", agents}, {"by", by}}.dump();
  publish(std::move(e));
  writeAudit(by == "user" ? "user" : requester(by), "kill_switch", "project:" + deps_.project.id,
             json{{"agents", agents}}, "ok");
  emit killed(QStringLiteral("project"));
}

void AgentManager::killAgent(const std::string& agentId, const std::string& by) {
  Agent* root = findAgent(agentId);
  if (root == nullptr) return;
  auto ids = descendants(agentId);
  ids.insert(ids.begin(), agentId);
  for (const auto& id : ids) {
    if (Agent* a = findAgent(id)) cancelAgent(*a, "kill switch");
  }
  ActivityEvent e;
  e.agentId = agentId;
  e.type = EventType::KillSwitch;
  e.status = EventStatus::Ok;
  e.summary = "Kill switch: " + root->name + " and its subagents stopped";
  e.outputJson = json{{"scope", "agent"}, {"agents", ids}, {"by", by}}.dump();
  publish(std::move(e));
  writeAudit(by == "user" ? "user" : requester(by), "kill_switch", "agent:" + agentId, json{{"agents", ids}}, "ok");
  emit killed(QStringLiteral("agent"));
  schedule();
}

void AgentManager::resumeScheduler() {
  if (!halted_) return;
  halted_ = false;
  writeAudit("user", "scheduler_resume", "project:" + deps_.project.id, json::object(), "ok");
  schedule();
}

// ---- views ----

std::vector<AgentManager::AgentView> AgentManager::agents() const {
  std::vector<AgentView> out;
  for (const auto& id : agentOrder_) {
    if (auto v = agent(id)) out.push_back(std::move(*v));
  }
  return out;
}

std::optional<AgentManager::AgentView> AgentManager::agent(const std::string& id) const {
  const Agent* a = findAgent(id);
  if (a == nullptr) return std::nullopt;
  AgentView v;
  v.id = a->id;
  v.name = a->name;
  v.role = a->role;
  v.parentId = a->parentId;
  v.depth = a->depth;
  v.state = a->state;
  v.model = a->model;
  v.taskId = a->taskId;
  v.handoffId = a->handoffId;
  v.usage = a->usage;
  if (a->active) v.usage.wallMs += deps_.clock->monotonicTimeUs() / 1000 - a->runStartedMs;
  v.budget = a->budget;
  v.permissions = a->perms;
  v.tools = a->tools;
  v.tainted = a->tainted;
  v.createdUs = a->createdUs;
  v.history = a->history;
  v.systemPrompt = systemPromptFor(a->handoff);
  v.instructions = a->instructions;
  v.lastError = a->lastError;
  v.handoff = a->handoff;
  return v;
}

std::string AgentManager::systemPromptFor(const HandoffPrompt& handoff) const {
  std::string system = std::string(core::tools::securityRules()) + "\n" + handoff.render();
  if (!deps_.project.instructions.empty()) system += "\n## Project instructions\n" + deps_.project.instructions;
  return system;
}

// ---- scheduler ----

void AgentManager::schedule() {
  if (pumpQueued_) return;
  pumpQueued_ = true;
  QTimer::singleShot(0, this, [this] {
    pumpQueued_ = false;
    pump();
  });
}

void AgentManager::pump() {
  if (halted_) return;
  // Tasks behind a failed or cancelled dependency can never run: say so once.
  for (const Task* st : graph_.stuck()) {
    Task* t = graph_.find(st->id);
    setTaskStatus(*t, TaskStatus::Blocked, "a dependency failed or was cancelled");
    escalate(kOrchestrator, kOrchestrator, t->id,
             "Task \"" + t->title + "\" cannot run because a dependency failed or was cancelled.");
  }
  const auto limit = static_cast<std::size_t>(std::max(1, deps_.project.limits.maxParallelTasks));
  const std::int64_t nowMs = deps_.clock->monotonicTimeUs() / 1000;
  std::int64_t nextWake = -1;
  for (const Task* rt : graph_.ready(nowMs)) {
    if (runningTasks() >= limit) break;
    Agent* a = findAgent(rt->assignee);
    if (a == nullptr || a->active) continue;  // unassigned (the orchestrator's own) or busy agent
    if (a->state != AgentState::Idle && a->state != AgentState::Done && a->state != AgentState::Error) continue;
    startTask(*a, *graph_.find(rt->id));
  }
  for (const Task* t : graph_.all()) {
    if (t->status == TaskStatus::Pending && t->notBeforeMs > nowMs) {
      nextWake = nextWake < 0 ? t->notBeforeMs : std::min(nextWake, t->notBeforeMs);
    }
  }
  if (nextWake >= 0) {
    QTimer::singleShot(static_cast<int>(std::max<std::int64_t>(1, nextWake - nowMs)), this, [this] { schedule(); });
  }
}

bool AgentManager::rateLimited() {
  const int perMinute = deps_.project.limits.toolCallsPerMinute;
  if (perMinute <= 0) return false;
  const std::int64_t now = deps_.clock->monotonicTimeUs() / 1000;
  while (!recentToolCalls_.empty() && recentToolCalls_.front() <= now - 60000) recentToolCalls_.pop_front();
  if (recentToolCalls_.size() >= static_cast<std::size_t>(perMinute)) return true;
  recentToolCalls_.push_back(now);
  return false;
}

void AgentManager::startTask(Agent& a, Task& t) {
  if (!freeStarts_.erase(t.id)) ++t.attempts;
  t.assignee = a.id;
  a.taskId = t.id;
  a.active = true;
  a.serial = ++nextSerial_;
  a.text.clear();
  a.toolErrors.clear();
  a.runStartedMs = deps_.clock->monotonicTimeUs() / 1000;
  setTaskStatus(t, TaskStatus::Running, "attempt " + std::to_string(t.attempts) + " by " + a.name);
  setState(a, AgentState::Running, "task " + t.title);

  if (deps_.taskTimeoutMs > 0) {
    auto* timer = new QTimer(this);
    timer->setSingleShot(true);
    const std::string agentId = a.id;
    const std::uint64_t serial = a.serial;
    connect(timer, &QTimer::timeout, this, [this, agentId, serial] {
      Agent* ag = findAgent(agentId);
      if (ag != nullptr && ag->active && ag->serial == serial) {
        stopRun(*ag);
        finishRun(*ag, false, "timeout", "the task timed out");
      }
    });
    timer->start(static_cast<int>(std::min<std::int64_t>(deps_.taskTimeoutMs, 24LL * 3600 * 1000)));
    taskTimers_[t.id] = timer;
  }
  if (a.budget.maxWallMs > 0) {
    const std::int64_t left = a.budget.maxWallMs - a.usage.wallMs;
    if (left <= 0) {
      blockOnBudget(a, "time");
      return;
    }
    a.wallTimer = new QTimer(this);
    a.wallTimer->setSingleShot(true);
    const std::string agentId = a.id;
    const std::uint64_t serial = a.serial;
    connect(a.wallTimer, &QTimer::timeout, this, [this, agentId, serial] {
      Agent* ag = findAgent(agentId);
      if (ag != nullptr && ag->active && ag->serial == serial) blockOnBudget(*ag, "time");
    });
    a.wallTimer->start(static_cast<int>(std::min<std::int64_t>(left, 24LL * 3600 * 1000)));
  }

  a.provider = deps_.providerFor ? deps_.providerFor(a.model) : nullptr;
  if (a.provider == nullptr) {
    finishRun(a, false, "no_provider", "no model provider is configured for " + (a.model.empty() ? "agents" : a.model));
    return;
  }
  p::ModelRequest req;
  req.model = a.model;
  req.system = systemPromptFor(a.handoff);
  std::string task = "Task " + t.id + ": " + t.title + "\n\n" + t.description;
  if (!t.input.empty()) task += "\n\nInput:\n" + t.input.dump(2, ' ', false, json::error_handler_t::replace);
  if (!t.output.empty() && t.attempts > 1) {
    task += "\n\nThe previous attempt ended with: " + cut(t.output.dump(), 2000);
  }
  p::ChatMessage user{core::chat::Role::User, {p::ContentBlock::textBlock(task)}};
  for (const auto& m : a.inbox) {
    const Agent* from = findAgent(m.from);
    user.content.push_back(p::ContentBlock::textBlock(
        m.from == kOrchestrator ? "[Message from the orchestrator]\n" + m.content
                                : core::agents::renderForRecipient(m, from != nullptr ? from->name : m.from)));
  }
  a.inbox.clear();
  a.instructions.clear();
  for (const auto& b : user.content) a.instructions += (a.instructions.empty() ? "" : "\n\n") + b.text;
  req.messages.push_back(std::move(user));
  if (deps_.registry != nullptr && a.provider->capabilities(a.model).toolUse) {
    const auto allowed = a.tools;
    const auto filter = deps_.toolFilter;
    req.tools = deps_.registry->definitions([allowed, filter](const core::tools::ITool& tool) {
      if (filter && !filter(tool)) return false;
      return std::any_of(allowed.begin(), allowed.end(), [&](const std::string& n) {
        return n == tool.name() || n == toolKey(tool) || n == tool.source() || n == tool.modelName();
      });
    });
  }
  a.request = std::move(req);
  streamRound(a);
}

void AgentManager::streamRound(Agent& a) {
  a.round.clear();
  a.results.clear();
  a.nextTool = 0;
  a.runningTools = false;
  a.tokensBeforeRound = a.usage.tokens;
  a.streaming = true;
  const std::string id = a.id;
  const std::uint64_t serial = a.serial;
  a.handle = a.provider->stream(a.request, this,
                                [this, id, serial](const p::StreamEvent& e) { onStreamEvent(id, serial, e); });
}

void AgentManager::onStreamEvent(const std::string& agentId, std::uint64_t serial, const p::StreamEvent& e) {
  Agent* ap = findAgent(agentId);
  if (ap == nullptr || !ap->active || ap->serial != serial) return;
  Agent& a = *ap;
  using Kind = p::StreamEvent::Kind;
  switch (e.kind) {
    case Kind::TextDelta:
      if (a.round.empty() || a.round.back().kind != p::ContentBlock::Kind::Text) {
        a.round.push_back(p::ContentBlock::textBlock({}));
      }
      a.round.back().text += e.text;
      a.text += e.text;
      a.usage.outputBytes += static_cast<std::int64_t>(e.text.size());
      if (a.budget.maxOutputBytes > 0 && a.usage.outputBytes >= a.budget.maxOutputBytes) {
        blockOnBudget(a, "output");
      }
      break;
    case Kind::Usage:
      a.usage.tokens = a.tokensBeforeRound + e.usage.inputTokens + e.usage.outputTokens;
      break;
    case Kind::ToolUseEnd: {
      p::ContentBlock b;
      b.kind = p::ContentBlock::Kind::ToolUse;
      b.toolUseId = e.toolId;
      b.toolName = e.toolName;
      b.input = e.input.is_object() ? e.input : json::object();
      a.round.push_back(std::move(b));
      break;
    }
    case Kind::MessageEnd: {
      a.streaming = false;
      persistAgent(a);
      if (const auto dim = core::agents::exhausted(a.budget, a.usage); dim == "tokens" || dim == "output") {
        blockOnBudget(a, dim);
        return;
      }
      const bool tools = std::any_of(a.round.begin(), a.round.end(),
                                     [](const p::ContentBlock& b) { return b.kind == p::ContentBlock::Kind::ToolUse; });
      if (e.stopReason == "tool_use" && tools) {
        runNextTool(a);
      } else {
        finishRun(a, true, {}, e.stopReason);
      }
      break;
    }
    case Kind::Error:
      a.streaming = false;
      finishRun(a, false, e.errorCode.empty() ? "error" : e.errorCode, e.text);
      break;
    case Kind::MessageStart:
    case Kind::ToolUseStart:
    case Kind::ToolUseDelta:
    case Kind::Reasoning:
      break;
  }
}

void AgentManager::runNextTool(Agent& a) {
  while (a.nextTool < a.round.size() && a.round[a.nextTool].kind != p::ContentBlock::Kind::ToolUse) ++a.nextTool;
  if (a.nextTool >= a.round.size()) {
    p::ChatMessage results{core::chat::Role::User, std::move(a.results)};
    for (const auto& m : a.inbox) {  // messages that arrived meanwhile
      const Agent* from = findAgent(m.from);
      results.content.push_back(p::ContentBlock::textBlock(
          m.from == kOrchestrator ? "[Message from the orchestrator]\n" + m.content
                                  : core::agents::renderForRecipient(m, from != nullptr ? from->name : m.from)));
    }
    a.inbox.clear();
    a.request.messages.push_back({core::chat::Role::Assistant, std::move(a.round)});
    a.request.messages.push_back(std::move(results));
    const std::int64_t nowMs = deps_.clock->monotonicTimeUs() / 1000;
    if (a.budget.maxWallMs > 0 && a.usage.wallMs + (nowMs - a.runStartedMs) >= a.budget.maxWallMs) {
      blockOnBudget(a, "time");
      return;
    }
    streamRound(a);
    return;
  }
  const auto& use = a.round[a.nextTool];
  auto fail = [&](const std::string& text) {
    onToolDone(a.id, a.serial, core::tools::ToolResult{false, text, json::object(), false}, false);
  };
  if (a.budget.maxToolCalls > 0 && a.usage.toolCalls >= a.budget.maxToolCalls) {
    blockOnBudget(a, "tool_calls");
    return;
  }
  const auto* tool = deps_.registry != nullptr ? deps_.registry->find(use.toolName) : nullptr;
  const bool allowed =
      tool != nullptr && (!deps_.toolFilter || deps_.toolFilter(*tool)) &&
      std::any_of(a.tools.begin(), a.tools.end(), [&](const std::string& n) {
        return n == tool->name() || n == toolKey(*tool) || n == tool->source() || n == tool->modelName();
      });
  if (!allowed) {
    fail("tool not available to this agent: " + use.toolName);
    return;
  }
  if (rateLimited()) {
    fail("rate limit: this project allows " + std::to_string(deps_.project.limits.toolCallsPerMinute) +
         " tool calls per minute; try again later");
    return;
  }
  ++a.usage.toolCalls;
  core::tools::ToolCall call;
  call.id = use.toolUseId;
  call.toolName = use.toolName;
  call.arguments = use.input;
  call.requestedByAgent = a.id;
  core::tools::ToolContext ctx = deps_.tools;
  if (!a.perms.roots.empty()) {
    ctx.roots.clear();
    for (const auto& r : a.perms.roots) ctx.roots.emplace_back(r);
  }
  ctx.projectId = deps_.project.id;
  ctx.agentId = a.id;
  ctx.taskId = a.taskId;
  a.runningTools = true;
  const std::string id = a.id;
  const std::uint64_t serial = a.serial;
  QPointer<AgentManager> self(this);
  deps_.executor->run(std::move(call), std::move(ctx), a.tainted,
                      [self, id, serial](const core::tools::ToolResult& r, bool stop) {
                        if (self) self->onToolDone(id, serial, r, stop);
                      });
}

void AgentManager::onToolDone(const std::string& agentId, std::uint64_t serial, const core::tools::ToolResult& result,
                              bool stopAgent) {
  Agent* ap = findAgent(agentId);
  if (ap == nullptr || !ap->active || ap->serial != serial || ap->nextTool >= ap->round.size()) return;
  Agent& a = *ap;
  a.runningTools = false;
  const auto& use = a.round[a.nextTool];
  const auto* tool = deps_.registry != nullptr ? deps_.registry->find(use.toolName) : nullptr;
  const std::string toolName = tool != nullptr ? tool->name() : use.toolName;
  if (result.untrusted) a.tainted = true;
  if (!result.ok && (result.text.starts_with("permission denied") || result.text.starts_with("tool not available"))) {
    // Spec 13.4.2: the denial is an error event and the agent's parent hears about it.
    a.toolErrors.push_back(toolName + ": " + result.text);
    ActivityEvent e;
    e.agentId = a.id;
    e.taskId = a.taskId;
    e.type = EventType::Error;
    e.status = EventStatus::Error;
    e.summary = a.name + ": " + toolName + " refused (" + cut(result.text, 160) + ")";
    publish(std::move(e));
    AgentMessage m;
    m.id = deps_.ids->next();
    m.from = a.id;
    m.to = a.parentId.empty() ? std::string(kOrchestrator) : a.parentId;
    m.type = MessageType::StatusUpdate;
    m.content = "Tool call " + toolName + " was refused: " + result.text;
    m.taskId = a.taskId;
    m.timeUs = deps_.clock->wallTimeUs();
    deliver(m, false);
  }
  p::ContentBlock block;
  block.kind = p::ContentBlock::Kind::ToolResult;
  block.toolUseId = use.toolUseId;
  block.isError = !result.ok;
  block.text = core::tools::wrapAsData(tool != nullptr ? toolKey(*tool) : use.toolName, result.text, result.untrusted);
  a.results.push_back(std::move(block));
  if (stopAgent) {
    cancelAgent(a, "the user chose deny and stop");
    schedule();
    return;
  }
  ++a.nextTool;
  runNextTool(a);
}

void AgentManager::stopRun(Agent& a) {
  if (a.wallTimer != nullptr) {
    a.wallTimer->stop();
    a.wallTimer->deleteLater();
    a.wallTimer = nullptr;
  }
  if (!a.active) return;
  if (a.streaming && a.provider != nullptr) a.provider->cancel(a.handle);
  if (a.runningTools && deps_.executor != nullptr) {
    const auto id = a.id;
    deps_.executor->cancelWhere([id](const core::tools::ToolContext& c) { return c.agentId == id; });
  }
  a.usage.wallMs += deps_.clock->monotonicTimeUs() / 1000 - a.runStartedMs;
  a.streaming = false;
  a.runningTools = false;
  a.active = false;
  ++a.serial;  // late callbacks of this run are ignored
}

void AgentManager::blockOnBudget(Agent& a, const std::string& dimension) {
  stopRun(a);
  setState(a, AgentState::Blocked, "budget exhausted: " + dimension);
  if (Task* t = graph_.find(a.taskId); t != nullptr && t->status == TaskStatus::Running) {
    t->output = {{"error", "budget exhausted: " + dimension}, {"partial", cut(a.text, kResultLimit)}};
    setTaskStatus(*t, TaskStatus::Blocked, "budget exhausted: " + dimension);
  }
  escalate(a.parentId.empty() ? std::string(kOrchestrator) : a.parentId, a.id, a.taskId,
           "Agent \"" + a.name + "\" stopped: its " + dimension +
               " budget is used up. Decide whether to retry the task (task.retry), give it to another agent or ask "
               "the user.");
  schedule();
}

void AgentManager::finishRun(Agent& a, bool ok, const std::string& errorKind, const std::string& detail) {
  if (a.active) {
    if (a.wallTimer != nullptr) {
      a.wallTimer->stop();
      a.wallTimer->deleteLater();
      a.wallTimer = nullptr;
    }
    a.usage.wallMs += deps_.clock->monotonicTimeUs() / 1000 - a.runStartedMs;
    a.active = false;
    a.streaming = false;
    a.runningTools = false;
    ++a.serial;
  }
  Task* t = graph_.find(a.taskId);
  const std::string parent = a.parentId.empty() ? std::string(kOrchestrator) : a.parentId;
  if (ok) {
    if (t != nullptr) {
      t->output = {{"text", cut(a.text, kResultLimit)}, {"agent", a.id}};
      if (!a.toolErrors.empty()) t->output["tool_errors"] = a.toolErrors;
      setTaskStatus(*t, TaskStatus::Done, "finished by " + a.name);
    }
    setState(a, AgentState::Done, "task finished");
    AgentMessage m;
    m.id = deps_.ids->next();
    m.from = a.id;
    m.to = parent;
    m.type = MessageType::Result;
    m.content = cut(a.text, kResultLimit);
    m.taskId = a.taskId;
    m.timeUs = deps_.clock->wallTimeUs();
    deliver(m, false);
    schedule();
    return;
  }
  setState(a, AgentState::Error, errorKind + ": " + detail);
  if (t != nullptr) {
    t->output = {{"error", detail}, {"kind", errorKind}};
    if (!a.text.empty()) t->output["partial"] = cut(a.text, kResultLimit);
    if (t->attempts < t->maxAttempts && deps_.retry.retryable.contains(errorKind)) {
      t->notBeforeMs = deps_.clock->monotonicTimeUs() / 1000 + deps_.retry.backoffMs(t->attempts);
      setTaskStatus(*t, TaskStatus::Pending, "retry after " + errorKind);
    } else {
      setTaskStatus(*t, TaskStatus::Failed, errorKind + ": " + detail);
      escalate(parent, a.id, t->id,
               "Task \"" + t->title + "\" failed after " + std::to_string(t->attempts) + " attempt(s): " + detail +
                   ". Retry it with a revised input (task.retry), give it to another agent, or ask the user.");
    }
  }
  schedule();
}

// ---- restore ----

AgentManager::Snapshot AgentManager::loadSnapshot(infra::db::Database& db, std::int64_t nowUs) {
  Snapshot s;
  s.pausedTasks = infra::db::AgentRepository::pauseUnfinished(db, nowUs);
  s.agents = infra::db::AgentRepository::agents(db);
  s.tasks = infra::db::AgentRepository::tasks(db);
  s.handoffs = infra::db::AgentRepository::handoffs(db);
  s.messages = infra::db::AgentRepository::messages(db);
  for (const auto& a : s.agents) {
    auto& h = s.history[a.id];
    for (auto& row : infra::db::AgentRepository::history(db, a.id)) h.push_back({row.state, row.reason, row.timeUs});
  }
  auto q = db.prepare("SELECT value FROM meta WHERE key='agents.plan'");
  if (q.step()) s.planJson = q.text(0);
  return s;
}

void AgentManager::restore(Snapshot s) {
  for (const auto& h : s.handoffs) {
    try {
      handoffs_[h.id] = HandoffPrompt::fromJson(json::parse(h.promptJson));
      handoffStatus_[h.id] = h.status == "created" ? "created" : h.status;
    } catch (const std::exception&) {
      continue;  // unreadable handoff: the agent that used it stays visible but cannot be resumed
    }
  }
  for (const auto& r : s.agents) {
    auto a = std::make_unique<Agent>();
    a->id = r.id;
    a->name = r.name;
    a->role = r.role;
    a->parentId = r.parentId.value_or("");
    a->model = r.model;
    a->state = r.state;
    a->createdUs = r.createdUs;
    if (auto h = s.history.find(r.id); h != s.history.end()) a->history = std::move(h->second);
    for (auto it = a->history.rbegin(); it != a->history.rend(); ++it) {
      if (it->state == AgentState::Error || it->state == AgentState::Blocked) {
        a->lastError = it->reason;
        break;
      }
    }
    const json cfg = json::parse(r.configJson, nullptr, false);
    if (cfg.is_object()) {
      try {
        a->handoff = HandoffPrompt::fromJson(cfg.value("handoff", json::object()));
      } catch (const std::exception&) {
        a->state = a->state == AgentState::Paused ? AgentState::Paused : a->state;
      }
      a->handoffId = cfg.value("handoff_id", "");
      a->depth = cfg.value("depth", 1);
      a->tools = cfg.value("tools", std::vector<std::string>{});
      try {
        a->perms = AgentPermissions::fromJson(cfg.value("permissions", json::object()));
      } catch (const std::exception&) {
        a->perms = AgentPermissions{};  // read only
      }
      a->budget = core::agents::Budget::fromJson(cfg.value("budget", json::object()), core::agents::Budget{});
      const auto u = cfg.value("usage", json::object());
      a->usage.tokens = u.value("tokens", std::int64_t{0});
      a->usage.toolCalls = u.value("tool_calls", 0);
      a->usage.wallMs = u.value("wall_ms", std::int64_t{0});
      a->usage.outputBytes = u.value("output_bytes", std::int64_t{0});
      a->tainted = cfg.value("tainted", false);
      a->taskId = cfg.value("task_id", "");
    }
    agentOrder_.push_back(a->id);
    agents_[a->id] = std::move(a);
  }
  for (const auto& id : agentOrder_) installPolicies(*agents_[id]);
  for (auto t : s.tasks) {
    std::erase_if(t.dependsOn, [this](const std::string& d) { return graph_.find(d) == nullptr; });
    try {
      graph_.add(std::move(t));
    } catch (const std::exception&) {
      continue;
    }
  }
  messages_ = std::move(s.messages);
  orchestratorRead_ = messages_.size();
  if (!s.planJson.empty()) {
    const json steps = json::parse(s.planJson, nullptr, false);
    if (steps.is_array()) {
      for (const auto& st : steps) {
        plan_.push_back({st.value("id", ""), st.value("text", ""), st.value("status", "pending")});
      }
    }
  }
  if (s.pausedTasks > 0) {
    ActivityEvent e;
    e.type = EventType::Plan;
    e.status = EventStatus::Pending;
    e.summary = std::to_string(s.pausedTasks) + " unfinished task(s) paused after a restart";
    publish(std::move(e));
  }
}

}  // namespace od::app
