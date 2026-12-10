#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json_fwd.hpp>

#include "od/core/tools/Tool.hpp"

namespace od::core::permissions {

using tools::RiskClass;

enum class Decision : std::uint8_t { Allow, Ask, Deny };

[[nodiscard]] std::string_view toString(Decision d) noexcept;

// Narrower scopes win (spec 11.2): task > agent > project > global.
enum class Scope : std::uint8_t { Global, Project, Agent, Task };

// One policy rule. Empty constraint lists match anything; a rule with constraints only matches a request that
// carries that kind of target.
struct Rule {
  std::string id{};  // shown as the reason
  Scope scope = Scope::Global;
  std::string scopeId{};   // project, agent or task id; empty for Global
  std::string tool = "*";  // "builtin:fs.write", "mcp:server:*", "*"
  std::optional<RiskClass> risk{};
  std::vector<std::string> paths{};     // globs over absolute, normalized paths: * within a segment, ** across
  std::vector<std::string> domains{};   // "example.com" exact, "*.example.com" any subdomain
  std::vector<std::string> programs{};  // exact program names (never a regex over a shell string)
  Decision decision = Decision::Ask;
};

// What the user said in a permission dialog.
struct Grant {
  enum class Kind : std::uint8_t { Task, AgentInProject };
  Kind kind = Kind::Task;
  std::string scopeId{};  // task id or agent id
  std::string projectId{};
  std::string tool{};  // qualified tool name
  RiskClass risk = RiskClass::Read;
  std::string target{};  // the path, domain or program it was granted for; empty = any
};

struct Request {
  std::string tool;  // qualified tool name, e.g. builtin:fs.write
  RiskClass risk = RiskClass::Read;
  std::optional<std::string> path;     // absolute, normalized, symlinks resolved
  std::optional<std::string> domain;   // lower-case host
  std::optional<std::string> program;  // program name for execute
  std::string projectId;
  std::string agentId;
  std::string taskId;
  bool tainted = false;  // the requester's context holds untrusted content (spec 11.2 taint tracking)
};

struct Policy {
  std::vector<std::string> workspaceRoots;  // reads inside are allowed by default; files outside are denied
  std::vector<std::string> readRoots;       // extra read-only roots (installed skills): reads allowed, nothing else
  std::vector<Rule> rules;
  // Spec 11.2: a project may opt out of "taint forces ask". Off by default; the UI warns.
  bool trustTaintedContext = false;
};

struct Verdict {
  Decision decision = Decision::Deny;
  std::string reason;  // which rule, grant or default decided

  bool operator==(const Verdict&) const = default;
};

// Pure decision function (spec 11.2): no I/O, no state.
[[nodiscard]] Verdict decide(const Policy& policy, const std::vector<Grant>& grants, const Request& request);

// Subagents get the intersection of policies (spec 11.2 inheritance): the most restrictive verdict wins.
[[nodiscard]] Verdict decideAll(const std::vector<const Policy*>& policies, const std::vector<Grant>& grants,
                                const Request& request);

// Global rules from the config's security.rules (already schema-validated). Entries that do not parse are skipped.
[[nodiscard]] std::vector<Rule> globalRulesFromJson(const nlohmann::json& rules);

// "Allow for this agent in the project" is not offered for delete or for execute outside a sandbox (spec 5.10.3).
[[nodiscard]] bool canGrantForAgent(RiskClass risk, bool sandboxed) noexcept;

// Glob over '/'-separated paths: '*' and '?' stay within a segment, '**' spans segments.
[[nodiscard]] bool globMatch(std::string_view pattern, std::string_view path) noexcept;
[[nodiscard]] bool domainMatch(std::string_view pattern, std::string_view host) noexcept;
// True when path equals root or lies below it (both absolute and normalized).
[[nodiscard]] bool isUnder(std::string_view path, std::string_view root) noexcept;

}  // namespace od::core::permissions
