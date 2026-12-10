#include "od/core/tools/ToolExecutor.hpp"

#include <utility>

#include <QPointer>

#include "od/core/util/Inbox.hpp"

namespace od::core::tools {

using events::ActivityEvent;
using events::EventStatus;
using events::EventType;
using nlohmann::json;
using permissions::Decision;

namespace {

constexpr std::size_t kEventTextLimit = 8 * 1024;
constexpr std::size_t kAuditValueLimit = 256;

// Long strings (file contents) are cut so audit records stay small; the timeline keeps the diff.
json shortened(const json& j) {
  if (j.is_string()) {
    const auto& s = j.get_ref<const std::string&>();
    return s.size() <= kAuditValueLimit ? j : json(s.substr(0, kAuditValueLimit) + "…");
  }
  if (j.is_object() || j.is_array()) {
    json out = j.is_object() ? json::object() : json::array();
    for (auto it = j.begin(); it != j.end(); ++it) {
      if (j.is_object()) {
        out[it.key()] = shortened(it.value());
      } else {
        out.push_back(shortened(it.value()));
      }
    }
    return out;
  }
  return j;
}

std::string dump(const json& j) {
  return j.dump(-1, ' ', false, json::error_handler_t::replace);
}

}  // namespace

struct ToolExecutor::Run {
  ToolCall call;
  ToolContext context;
  bool tainted = false;
  Done done;
  ITool* tool = nullptr;
  PreparedCall prepared;
  permissions::Request request;
  std::string decision = "allow";
  std::string decisionSource;
  std::string callEventId;
  std::int64_t startedUs = 0;
  bool stopAgent = false;
  bool finished = false;
  std::string promptId;  // while a prompt is open
  std::atomic<bool> cancel{false};
};

ToolExecutor::ToolExecutor(ToolRegistry& registry, events::EventBus& bus, const util::IClock& clock, AuditSink audit,
                           Sanitizer sanitizer, QObject* parent)
    : QObject(parent),
      registry_(registry),
      bus_(bus),
      clock_(clock),
      audit_(std::move(audit)),
      sanitizer_(std::move(sanitizer)) {
  pool_.setMaxThreadCount(4);
}

ToolExecutor::~ToolExecutor() {
  cancelAll();
  pool_.waitForDone();
}

void ToolExecutor::setPolicy(permissions::Policy policy) {
  policy_ = std::move(policy);
}

void ToolExecutor::setProjectPolicy(const std::string& projectId, permissions::Policy policy) {
  projectPolicies_[projectId] = std::move(policy);
}

void ToolExecutor::clearProjectPolicy(const std::string& projectId) {
  projectPolicies_.erase(projectId);
}

void ToolExecutor::setAgentPolicies(const std::string& agentId, std::vector<permissions::Policy> chain) {
  agentPolicies_[agentId] = std::move(chain);
}

void ToolExecutor::clearAgentPolicies(const std::string& agentId) {
  agentPolicies_.erase(agentId);
}

void ToolExecutor::setPrompter(IPermissionPrompter* prompter) {
  prompter_ = prompter;
}

void ToolExecutor::writeAudit(const Run& run, const std::string& action, const std::string& decision,
                              const std::string& source, const std::string& result) {
  if (!audit_) {
    return;
  }
  audit::AuditEntry e;
  e.projectId = run.context.projectId;
  e.timeUs = clock_.wallTimeUs();
  e.actor = run.call.requestedByAgent.empty() ? "agent:assistant" : "agent:" + run.call.requestedByAgent;
  e.action = action;
  e.target = run.call.qualifiedName() + (run.prepared.path      ? " " + *run.prepared.path
                                         : run.prepared.domain  ? " " + *run.prepared.domain
                                         : run.prepared.program ? " " + *run.prepared.program
                                                                : std::string());
  const std::string params = dump(shortened(run.call.arguments));
  e.paramsJson = sanitizer_ ? sanitizer_(params) : params;
  e.decision = decision;
  e.decisionSource = source;
  e.result = result;
  audit_(std::move(e));
}

void ToolExecutor::run(ToolCall call, ToolContext context, bool tainted, Done done) {
  auto r = std::make_shared<Run>();
  r->call = std::move(call);
  r->context = std::move(context);
  r->context.cancel = &r->cancel;
  r->tainted = tainted;
  r->done = std::move(done);
  r->startedUs = clock_.monotonicTimeUs();
  r->tool = registry_.find(r->call.toolName);

  ActivityEvent e;
  e.projectId = r->context.projectId;
  if (!r->context.agentId.empty()) e.agentId = r->context.agentId;
  if (!r->context.taskId.empty()) e.taskId = r->context.taskId;
  e.type = EventType::ToolCall;
  e.status = EventStatus::Running;
  e.summary = r->call.toolName;
  e.inputJson = dump(json{{"tool", r->call.toolName}, {"source", r->call.source}, {"arguments", r->call.arguments}});
  r->callEventId = bus_.publish(e).id;

  if (r->tool == nullptr) {
    r->decision = "deny";
    r->decisionSource = "unknown tool";
    finish(r, ToolResult{false, "unknown tool: " + r->call.toolName, json::object(), false});
    return;
  }
  r->call.toolName = r->tool->name();  // the model may use the fs_read spelling
  r->call.source = r->tool->source();
  running_.insert(r);
  const auto inbox = util::Inbox::of(this);
  pool_.start([this, r, inbox] {
    PreparedCall p;
    try {
      p = r->tool->prepare(r->context, r->call.arguments);
    } catch (const std::exception& ex) {
      p.error = std::string("invalid call: ") + ex.what();
    }
    inbox.post([this, r, p = std::move(p)]() mutable {
      r->prepared = std::move(p);
      decide(r);
    });
  });
}

void ToolExecutor::decide(const std::shared_ptr<Run>& r) {
  if (r->cancel) {
    finish(r, ToolResult{false, "cancelled", json::object(), false});
    return;
  }
  const PreparedCall& p = r->prepared;
  r->call.risk = p.risk;
  if (!p.error.empty()) {
    r->decision = "";
    finish(r, ToolResult{false, p.error, json::object(), false});
    return;
  }
  permissions::Request q;
  q.tool = r->call.qualifiedName();
  q.risk = p.risk;
  q.path = p.path;
  q.domain = p.domain;
  q.program = p.program;
  q.projectId = r->context.projectId;
  q.agentId = r->context.agentId;
  q.taskId = r->context.taskId;
  q.tainted = r->tainted;
  r->request = q;
  const auto project = projectPolicies_.find(q.projectId);
  std::vector<const permissions::Policy*> policies{project != projectPolicies_.end() ? &project->second : &policy_};
  if (const auto agent = agentPolicies_.find(q.agentId); agent != agentPolicies_.end()) {
    for (const auto& p2 : agent->second) policies.push_back(&p2);
  }
  permissions::Verdict v = permissions::decideAll(policies, grants_, q);
  if (p.alwaysAsk && v.decision == Decision::Allow) {
    v = {Decision::Ask, p.askReason.empty() ? std::string("this tool always asks") : p.askReason};
  }
  r->decision = std::string(permissions::toString(v.decision));
  r->decisionSource = v.reason;

  if (v.decision == Decision::Allow) {
    if (isSideEffect(p.risk)) {
      writeAudit(*r, "permission_decision", "allow", v.reason, "");
    }
    execute(r);
    return;
  }
  if (v.decision == Decision::Deny || prompter_ == nullptr) {
    r->decision = "deny";
    if (prompter_ == nullptr && v.decision == Decision::Ask) {
      r->decisionSource = "no one to ask: " + v.reason;
    }
    writeAudit(*r, "permission_decision", "deny", r->decisionSource, "");
    finish(r, ToolResult{false, "permission denied: " + r->decisionSource, json::object(), false});
    return;
  }

  ActivityEvent e;
  e.projectId = r->context.projectId;
  if (!r->context.agentId.empty()) e.agentId = r->context.agentId;
  if (!r->context.taskId.empty()) e.taskId = r->context.taskId;
  e.parentEventId = r->callEventId;
  e.type = EventType::PermissionRequest;
  e.status = EventStatus::AwaitingApproval;
  e.summary = p.summary;
  e.inputJson = dump(json{{"tool", q.tool},
                          {"risk", toString(p.risk)},
                          {"reason", v.reason},
                          {"tainted", r->tainted},
                          {"preview", p.preview}});
  bus_.publish(e);

  PermissionPrompt prompt;
  prompt.id = std::to_string(++nextPrompt_);
  prompt.call = r->call;
  prompt.prepared = p;
  prompt.request = q;
  prompt.verdictReason = v.reason;
  prompt.agentGrantAllowed = !p.alwaysAsk && !q.agentId.empty() && permissions::canGrantForAgent(p.risk, p.sandboxed);
  r->promptId = prompt.id;
  const auto inbox = util::Inbox::of(this);
  prompter_->ask(prompt,
                 [this, r, inbox](PromptAnswer answer) { inbox.post([this, r, answer] { answered(r, answer); }); });
}

void ToolExecutor::answered(const std::shared_ptr<Run>& r, PromptAnswer answer) {
  r->promptId.clear();
  if (r->finished) {
    return;
  }
  const bool allowed =
      answer == PromptAnswer::AllowOnce || answer == PromptAnswer::AllowTask || answer == PromptAnswer::AllowAgent;
  std::string source = "user";
  const auto& q = r->request;
  const std::string target = q.path ? *q.path : q.domain ? *q.domain : q.program ? *q.program : std::string();
  if (answer == PromptAnswer::AllowTask && !q.taskId.empty()) {
    grants_.push_back({permissions::Grant::Kind::Task, q.taskId, q.projectId, q.tool, q.risk, target});
    source = "user: allow for this task";
  } else if (answer == PromptAnswer::AllowAgent && !q.agentId.empty() &&
             permissions::canGrantForAgent(q.risk, r->prepared.sandboxed)) {
    grants_.push_back({permissions::Grant::Kind::AgentInProject, q.agentId, q.projectId, q.tool, q.risk, {}});
    source = "user: allow for this agent";
  } else if (allowed) {
    source = "user: allow once";
  } else {
    source = answer == PromptAnswer::DenyAndStop ? "user: deny and stop" : "user: deny";
  }
  r->decision = allowed ? "allow" : "deny";
  r->decisionSource = source;
  r->stopAgent = answer == PromptAnswer::DenyAndStop;

  ActivityEvent e;
  e.projectId = r->context.projectId;
  if (!r->context.agentId.empty()) e.agentId = r->context.agentId;
  if (!r->context.taskId.empty()) e.taskId = r->context.taskId;
  e.parentEventId = r->callEventId;
  e.type = EventType::PermissionDecision;
  e.status = allowed ? EventStatus::Ok : EventStatus::Cancelled;
  e.summary = (allowed ? "Allowed: " : "Denied: ") + r->prepared.summary;
  e.outputJson = dump(json{{"decision", r->decision}, {"by", source}});
  bus_.publish(e);
  writeAudit(*r, "permission_decision", r->decision, source, "");

  if (!allowed || r->cancel) {
    finish(r, ToolResult{false, r->cancel ? "cancelled" : "permission denied by the user", json::object(), false});
    return;
  }
  execute(r);
}

void ToolExecutor::execute(const std::shared_ptr<Run>& r) {
  if (r->tool->isAsync()) {
    QPointer<ToolExecutor> self(this);
    r->tool->executeAsync(r->context, r->call.arguments, r->prepared, [self, r](ToolResult result) {
      if (self && !r->finished) {
        self->finish(r, std::move(result));
      }
    });
    return;
  }
  const auto inbox = util::Inbox::of(this);
  pool_.start([this, r, inbox] {
    ToolResult result;
    try {
      result = r->tool->execute(r->context, r->call.arguments, r->prepared);
    } catch (const std::exception& ex) {
      result = ToolResult{false, std::string("tool failed: ") + ex.what(), json::object(), false};
    }
    if (r->cancel && !result.ok) {
      result.text = "cancelled: " + result.text;
    }
    inbox.post([this, r, result = std::move(result)]() mutable { finish(r, std::move(result)); });
  });
}

void ToolExecutor::finish(const std::shared_ptr<Run>& r, ToolResult result) {
  if (r->finished) {
    return;
  }
  r->finished = true;
  running_.erase(r);
  const auto durationMs = (clock_.monotonicTimeUs() - r->startedUs) / 1000;
  const bool cancelled = r->cancel.load();

  ActivityEvent e;
  e.projectId = r->context.projectId;
  if (!r->context.agentId.empty()) e.agentId = r->context.agentId;
  if (!r->context.taskId.empty()) e.taskId = r->context.taskId;
  e.parentEventId = r->callEventId;
  e.type = EventType::ToolResult;
  e.status = result.ok ? EventStatus::Ok : cancelled ? EventStatus::Cancelled : EventStatus::Error;
  e.summary = (r->prepared.summary.empty() ? r->call.toolName : r->prepared.summary) + (result.ok ? "" : " – failed");
  std::string text =
      result.text.size() > kEventTextLimit ? result.text.substr(0, kEventTextLimit) + "\n[…]" : result.text;
  e.outputJson = dump(
      json{{"text", text}, {"details", result.details}, {"decision", r->decision}, {"decisionBy", r->decisionSource}});
  e.durationMs = durationMs;
  e.trustLevel = result.untrusted ? events::TrustLevel::Untrusted : events::TrustLevel::Trusted;
  bus_.publish(e);

  const std::string kind = result.details.value("kind", "");
  if (result.ok && (kind == "create" || kind == "modify" || kind == "delete")) {
    ActivityEvent f;
    f.projectId = e.projectId;
    f.agentId = e.agentId;
    f.taskId = e.taskId;
    f.parentEventId = r->callEventId;
    f.type = EventType::FileChange;
    f.status = EventStatus::Ok;
    f.summary = r->prepared.summary;
    f.outputJson = dump(result.details);
    bus_.publish(f);
  }
  std::string outcome = result.ok ? "ok" : cancelled ? "cancelled" : "error: " + result.text.substr(0, 200);
  if (r->decision == "deny") {
    outcome = "denied";
  }
  writeAudit(*r, "tool_call", r->decision, r->decisionSource, outcome);
  if (r->done) {
    r->done(result, r->stopAgent);
  }
}

void ToolExecutor::cancelWhere(const std::function<bool(const ToolContext&)>& match) {
  std::vector<std::string> prompts;
  for (const auto& r : running_) {
    if (match(r->context)) {
      r->cancel = true;
      if (!r->promptId.empty()) prompts.push_back(std::exchange(r->promptId, std::string()));
    }
  }
  if (prompter_ != nullptr) {
    for (const auto& id : prompts) prompter_->cancel(id);
  }
}

void ToolExecutor::cancelAll() {
  for (const auto& r : running_) {
    r->cancel = true;
  }
  if (prompter_ != nullptr) {
    prompter_->cancelAll();
  }
}

}  // namespace od::core::tools
