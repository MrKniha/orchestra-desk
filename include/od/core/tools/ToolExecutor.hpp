#pragma once

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <QObject>
#include <QThreadPool>

#include "od/core/audit/Audit.hpp"
#include "od/core/events/EventBus.hpp"
#include "od/core/permissions/Permission.hpp"
#include "od/core/tools/ITool.hpp"
#include "od/core/util/Clock.hpp"

namespace od::core::tools {

// Spec 5.10.3. "Allow for this agent" is not offered for delete or unsandboxed execute.
enum class PromptAnswer : std::uint8_t { AllowOnce, AllowTask, AllowAgent, Deny, DenyAndStop };

struct PermissionPrompt {
  std::string id;
  ToolCall call;
  PreparedCall prepared;
  permissions::Request request;
  std::string verdictReason;  // why it is asked (rule, default, taint)
  bool agentGrantAllowed = false;
};

// The UI side of "ask" (PermissionDialog). Answers arrive later, on the GUI thread.
class IPermissionPrompter {
 public:
  virtual ~IPermissionPrompter() = default;
  virtual void ask(const PermissionPrompt& prompt, std::function<void(PromptAnswer)> answer) = 0;
  virtual void cancelAll() = 0;  // pending prompts answer Deny (kill switch)
  // One pending prompt answers Deny (kill switch for a project or an agent). Unknown ids are ignored.
  virtual void cancel(const std::string& /*promptId*/) {}
};

// One pipeline for every tool call (spec 4.3 module 6): prepare → permission (allow/ask/deny) → execute on a worker
// thread → events, audit. Lives on the GUI thread; callbacks arrive there.
class ToolExecutor final : public QObject {
  Q_OBJECT

 public:
  using AuditSink = std::function<void(audit::AuditEntry)>;
  using Sanitizer = events::EventBus::Sanitizer;
  // stopAgent: the user chose "Deny and stop".
  using Done = std::function<void(const ToolResult& result, bool stopAgent)>;

  ToolExecutor(ToolRegistry& registry, events::EventBus& bus, const util::IClock& clock, AuditSink audit,
               Sanitizer sanitizer, QObject* parent = nullptr);
  ~ToolExecutor() override;  // cancels and waits for running tools

  void setPolicy(permissions::Policy policy);
  [[nodiscard]] const permissions::Policy& policy() const { return policy_; }
  // Calls whose context names this project are decided by its policy (its roots and rules) instead (spec 9.1).
  void setProjectPolicy(const std::string& projectId, permissions::Policy policy);
  void clearProjectPolicy(const std::string& projectId);
  // Spec 11.2 inheritance: calls of this agent must pass every policy in `chain` too (its own and its ancestors').
  void setAgentPolicies(const std::string& agentId, std::vector<permissions::Policy> chain);
  void clearAgentPolicies(const std::string& agentId);
  void setPrompter(IPermissionPrompter* prompter);

  void run(ToolCall call, ToolContext context, bool tainted, Done done);
  // Kill switch: cancels running tools and denies pending prompts.
  void cancelAll();
  // Cancels the calls whose context matches (a project, an agent and its subagents) and denies their prompts.
  void cancelWhere(const std::function<bool(const ToolContext&)>& match);
  [[nodiscard]] std::size_t running() const { return running_.size(); }
  [[nodiscard]] const std::vector<permissions::Grant>& grants() const { return grants_; }

 private:
  struct Run;
  void decide(const std::shared_ptr<Run>& run);
  void answered(const std::shared_ptr<Run>& run, PromptAnswer answer);
  void execute(const std::shared_ptr<Run>& run);
  void finish(const std::shared_ptr<Run>& run, ToolResult result);
  void writeAudit(const Run& run, const std::string& action, const std::string& decision, const std::string& source,
                  const std::string& result);

  ToolRegistry& registry_;
  events::EventBus& bus_;
  const util::IClock& clock_;
  AuditSink audit_;
  Sanitizer sanitizer_;
  IPermissionPrompter* prompter_ = nullptr;
  permissions::Policy policy_;
  std::map<std::string, permissions::Policy> projectPolicies_;
  std::map<std::string, std::vector<permissions::Policy>> agentPolicies_;
  std::vector<permissions::Grant> grants_;
  std::set<std::shared_ptr<Run>> running_;
  QThreadPool pool_;
  std::uint64_t nextPrompt_ = 0;
};

}  // namespace od::core::tools
