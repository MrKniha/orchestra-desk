#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <QObject>

#include "od/core/agents/Agents.hpp"
#include "od/core/agents/Handoff.hpp"
#include "od/core/agents/TaskGraph.hpp"
#include "od/core/audit/Audit.hpp"
#include "od/core/events/EventBus.hpp"
#include "od/core/projects/Project.hpp"
#include "od/core/providers/Provider.hpp"
#include "od/core/tools/ToolExecutor.hpp"
#include "od/core/util/Clock.hpp"
#include "od/core/util/Uuid.hpp"
#include "od/infra/db/AgentRepository.hpp"
#include "od/infra/db/DbWriteQueue.hpp"

class QTimer;

namespace od::app {

// Spec 10.2: the user approves, edits or rejects a handoff before the agent starts. Answers arrive on the GUI thread.
struct HandoffDecision {
  enum class Kind : std::uint8_t { Approve, Edit, Reject };
  Kind kind = Kind::Reject;
  core::agents::HandoffPrompt edited;  // Edit: the prompt as the user changed it
};

class IHandoffApprover {
 public:
  virtual ~IHandoffApprover() = default;
  virtual void review(const core::agents::HandoffPrompt& prompt, const std::string& rendered,
                      std::function<void(HandoffDecision)> done) = 0;
  virtual void cancel(const std::string& handoffId) = 0;  // kill switch: the review answers Reject
};

// user.ask (spec 9.3): a question in the chat and on the overview card. An empty answer means "no answer".
class IUserAsker {
 public:
  virtual ~IUserAsker() = default;
  virtual void ask(const std::string& id, const std::string& question, const std::vector<std::string>& options,
                   std::function<void(std::string)> done) = 0;
  virtual void cancel(const std::string& id) = 0;
};

// The orchestrator's chat assistant calls tools as agent "chat"; inside the manager it is the orchestrator.
inline constexpr const char* kOrchestrator = "orchestrator";

// Multi-agent orchestration of one open project (spec 9.3-9.5, 10, 11.5): agents with budgets and a state machine,
// the task DAG and its scheduler, handoffs with preview, mailboxes, and the kill switch. Lives on the GUI thread;
// model streams and tool calls answer there. Every change is persisted to project.db and published as an event.
class AgentManager final : public QObject {
  Q_OBJECT

 public:
  struct Deps {
    core::projects::ProjectInfo project;
    core::tools::ToolContext tools;  // the project's roots and backups folder
    std::shared_ptr<infra::db::DbWriteQueue> writer;
    core::events::EventBus* bus = nullptr;
    const core::util::IClock* clock = nullptr;
    core::util::UuidV7Generator* ids = nullptr;
    core::tools::ToolExecutor* executor = nullptr;
    const core::tools::ToolRegistry* registry = nullptr;
    // Model for an agent (empty = the project's or app's default); nullptr = none configured.
    std::function<core::providers::IModelProvider*(const std::string& model)> providerFor;
    std::function<std::string()> defaultModel;
    std::function<void(core::audit::AuditEntry)> audit;
    // The project's tool filter (only its MCP servers); applied on top of each agent's own tool list.
    std::function<bool(const core::tools::ITool&)> toolFilter;
    core::agents::RetryPolicy retry;
    std::int64_t taskTimeoutMs = 30LL * 60 * 1000;
  };

  struct StateEntry {
    core::agents::AgentState state = core::agents::AgentState::Idle;
    std::string reason;
    std::int64_t timeUs = 0;
  };

  struct AgentView {
    std::string id;
    std::string name;
    std::string role;
    std::string parentId;  // empty = started by the orchestrator
    int depth = 1;
    core::agents::AgentState state = core::agents::AgentState::Idle;
    std::string model;
    std::string taskId;
    std::string handoffId;
    core::agents::Usage usage;
    core::agents::Budget budget;
    core::agents::AgentPermissions permissions;
    std::vector<std::string> tools;
    bool tainted = false;
    std::int64_t createdUs = 0;
    std::vector<StateEntry> history;  // oldest first
    std::string systemPrompt;         // exactly what the model gets as system prompt
    std::string instructions;         // the last task message it received (empty before its first task)
    std::string lastError;
    core::agents::HandoffPrompt handoff;
  };

  struct PlanStep {
    std::string id;
    std::string text;
    std::string status = "pending";  // pending, running, done, skipped, failed
  };

  explicit AgentManager(Deps deps, QObject* parent = nullptr);
  ~AgentManager() override;

  [[nodiscard]] const std::string& projectId() const { return deps_.project.id; }
  void setProject(const core::projects::ProjectInfo& project);  // limits, preview policy, filter changes
  void setToolFilter(std::function<bool(const core::tools::ITool&)> filter) { deps_.toolFilter = std::move(filter); }
  void setApprover(IHandoffApprover* approver) { approver_ = approver; }
  void setAsker(IUserAsker* asker) { asker_ = asker; }

  // What a project left behind (spec 9.5): unfinished tasks and active agents come back paused, never running.
  struct Snapshot {
    std::vector<infra::db::AgentRecord> agents;
    std::vector<core::agents::Task> tasks;
    std::vector<infra::db::HandoffRecord> handoffs;
    std::vector<core::agents::AgentMessage> messages;
    std::string planJson;
    int pausedTasks = 0;
    std::map<std::string, std::vector<StateEntry>> history;  // per agent
  };
  // Pauses unfinished work and reads it. Runs on the project's writer thread (it writes) or in tests.
  [[nodiscard]] static Snapshot loadSnapshot(infra::db::Database& db, std::int64_t nowUs);
  // GUI thread, once, before anything else happens in this manager.
  void restore(Snapshot snapshot);

  // ---- orchestrator API (the tools call these; each returns an error text, empty on success) ----
  std::vector<PlanStep> createPlan(const std::vector<std::string>& steps, const std::string& by);
  std::string updatePlanStep(const std::string& stepId, const std::string& status, const std::string& by);

  struct NewTask {
    std::string title;
    std::string description;
    int priority = 2;
    std::vector<std::string> dependsOn;
    std::string assignee;
    nlohmann::json input = nlohmann::json::object();
    std::optional<int> maxAttempts;
  };
  // Returns the id; throws std::invalid_argument (unknown dependency or agent, cycle, bad priority).
  std::string createTask(NewTask t, const std::string& by);
  // Fields present in `changes` are updated: title, description, priority, depends_on, assignee, status (done with
  // output, for work the orchestrator did itself), output.
  std::string updateTask(const std::string& id, const nlohmann::json& changes, const std::string& by);
  std::string cancelTask(const std::string& id, const std::string& by);
  std::string retryTask(const std::string& id, const std::optional<nlohmann::json>& revisedInput,
                        const std::string& by);

  // Validates and stores a handoff from `by`. Returns the id or throws std::invalid_argument.
  std::string createHandoff(core::agents::HandoffPrompt prompt, const std::string& by);
  // Starts an agent from a stored handoff after its preview (if the policy wants one). `done(agentId, error)`.
  void spawn(const std::string& handoffId, const std::string& by, const std::string& name, const std::string& model,
             std::function<void(std::string, std::string)> done);

  std::string sendMessage(const std::string& from, const std::string& to, core::agents::MessageType type,
                          const std::string& content, const std::vector<std::string>& attachments);
  // Waits until every id (agent or task) has settled or the timeout passed; `done` gets their status as JSON.
  void wait(const std::vector<std::string>& ids, std::int64_t timeoutMs, std::function<void(nlohmann::json)> done);
  std::string pause(const std::string& agentId, const std::string& by);
  std::string resume(const std::string& agentId, const std::string& by);
  std::string cancel(const std::string& agentId, const std::string& by);
  // Status, output and errors of the tasks, plus messages to the orchestrator it has not collected yet.
  [[nodiscard]] nlohmann::json collect(const std::vector<std::string>& taskIds);
  void askUser(const std::string& question, const std::vector<std::string>& options,
               std::function<void(std::string)> done);

  // ---- kill switch (spec 11.5) ----
  // Whole project: every agent and its tools, pending prompts, previews and questions; the scheduler stops until
  // resumeScheduler(). Agent mode: that agent and its subagents.
  void killProject(const std::string& by);
  void killAgent(const std::string& agentId, const std::string& by);
  void resumeScheduler();
  [[nodiscard]] bool schedulerHalted() const { return halted_; }

  // ---- views ----
  [[nodiscard]] std::vector<AgentView> agents() const;
  [[nodiscard]] std::optional<AgentView> agent(const std::string& id) const;
  [[nodiscard]] const core::agents::TaskGraph& tasks() const { return graph_; }
  [[nodiscard]] const std::vector<PlanStep>& plan() const { return plan_; }
  [[nodiscard]] std::vector<core::agents::AgentMessage> messagesFor(const std::string& agentId) const;
  [[nodiscard]] const std::vector<core::agents::AgentMessage>& messages() const { return messages_; }
  [[nodiscard]] std::optional<core::agents::HandoffPrompt> handoff(const std::string& id) const;
  [[nodiscard]] std::size_t activeAgents() const;
  [[nodiscard]] std::size_t runningTasks() const { return graph_.count(core::agents::TaskStatus::Running); }
  // Canonical id of a requester ("chat" and "" are the orchestrator).
  [[nodiscard]] static std::string requester(const std::string& agentId);
  // System prompt an agent with this handoff gets: security rules, the rendered handoff, project instructions.
  [[nodiscard]] std::string systemPromptFor(const core::agents::HandoffPrompt& handoff) const;

 signals:
  void agentChanged(const QString& agentId);
  void taskChanged(const QString& taskId);
  void planChanged();
  void messagePosted(const QString& from, const QString& to);
  void killed(const QString& scope);

 private:
  struct Agent;
  struct Waiter;

  Agent* findAgent(const std::string& id);
  [[nodiscard]] const Agent* findAgent(const std::string& id) const;
  void setState(Agent& a, core::agents::AgentState to, const std::string& reason);
  void setTaskStatus(core::agents::Task& t, core::agents::TaskStatus to, const std::string& reason);
  void persistAgent(const Agent& a);
  void persistTask(const core::agents::Task& t);
  void persistPlan();
  void writeAudit(const std::string& actor, const std::string& action, const std::string& target,
                  const nlohmann::json& params, const std::string& result);
  void publish(core::events::ActivityEvent e);
  void installPolicies(const Agent& a);
  [[nodiscard]] core::agents::AgentPermissions permissionsOf(const std::string& requester) const;
  [[nodiscard]] std::vector<std::string> toolsOf(const std::string& requester) const;
  [[nodiscard]] int depthOf(const std::string& requester) const;
  [[nodiscard]] std::vector<std::string> descendants(const std::string& agentId) const;
  void startAgent(Agent& a, const std::string& handoffStatus, std::function<void(std::string, std::string)> done);

  // Scheduler and agent runs.
  void schedule();  // deferred pump: coalesces many changes into one pass
  void pump();
  void startTask(Agent& a, core::agents::Task& t);
  void streamRound(Agent& a);
  void onStreamEvent(const std::string& agentId, std::uint64_t serial, const core::providers::StreamEvent& e);
  void runNextTool(Agent& a);
  void onToolDone(const std::string& agentId, std::uint64_t serial, const core::tools::ToolResult& result,
                  bool stopAgent);
  void finishRun(Agent& a, bool ok, const std::string& errorKind, const std::string& detail);
  void blockOnBudget(Agent& a, const std::string& dimension);
  void stopRun(Agent& a);  // cancels its stream and tools; the run's callbacks are ignored afterwards
  void escalate(const std::string& to, const std::string& from, const std::string& taskId, const std::string& text);
  void deliver(const core::agents::AgentMessage& m, bool trusted);
  void checkWaiters();
  [[nodiscard]] bool settled(const std::string& id) const;
  [[nodiscard]] nlohmann::json statusOf(const std::string& id) const;
  [[nodiscard]] bool rateLimited();
  void cancelAgent(Agent& a, const std::string& reason);

  Deps deps_;
  IHandoffApprover* approver_ = nullptr;
  IUserAsker* asker_ = nullptr;
  core::agents::PreviewPolicy preview_ = core::agents::PreviewPolicy::WhenPermissionsExpand;
  std::map<std::string, std::unique_ptr<Agent>> agents_;
  std::vector<std::string> agentOrder_;
  core::agents::TaskGraph graph_;
  std::vector<PlanStep> plan_;
  std::map<std::string, core::agents::HandoffPrompt> handoffs_;
  std::map<std::string, std::string> handoffStatus_;
  std::set<std::string> pendingReviews_;  // handoff ids in preview
  std::set<std::string> pendingQuestions_;
  std::vector<core::agents::AgentMessage> messages_;
  std::vector<std::unique_ptr<Waiter>> waiters_;
  std::map<std::string, QTimer*> taskTimers_;
  std::deque<std::int64_t> recentToolCalls_;  // monotonic ms, for the per-project rate limit
  bool halted_ = false;
  bool pumpQueued_ = false;
  std::uint64_t nextSerial_ = 0;
  std::set<std::string> freeStarts_;  // resumed tasks: the restart does not count as an attempt
  std::size_t orchestratorRead_ = 0;  // messages_ index up to which the orchestrator has collected its messages
};

// Orchestrator tools only change orchestration state (side effects still go through the agents' own tools), so a
// project allows them by default; the project's own rules can still make them ask or deny.
[[nodiscard]] core::permissions::Rule orchestrationRule();

// Spec 9.3 orchestrator tools (plan.*, task.*, handoff.create, agent.*, results.collect, user.ask). They act on the
// AgentManager of the calling project; outside a project they fail.
void registerOrchestratorTools(core::tools::ToolRegistry& registry,
                               std::function<AgentManager*(const std::string& projectId)> lookup);

}  // namespace od::app
