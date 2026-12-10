#include "od/core/permissions/Permission.hpp"

#include <algorithm>

#include <nlohmann/json.hpp>

namespace od::core::permissions {
namespace {

int severity(Decision d) {
  return d == Decision::Allow ? 0 : d == Decision::Ask ? 1 : 2;
}

bool toolMatch(std::string_view pattern, std::string_view tool) {
  if (pattern == "*" || pattern == tool) {
    return true;
  }
  // "mcp:server:*" matches every tool of that server.
  return pattern.size() >= 2 && pattern.substr(pattern.size() - 2) == ":*" &&
         tool.substr(0, pattern.size() - 1) == pattern.substr(0, pattern.size() - 1);
}

bool anyOf(const std::vector<std::string>& patterns, const std::optional<std::string>& value,
           bool (*match)(std::string_view, std::string_view) noexcept) {
  if (patterns.empty()) {
    return true;
  }
  return value && std::any_of(patterns.begin(), patterns.end(), [&](const auto& p) { return match(p, *value); });
}

bool exactMatch(std::string_view a, std::string_view b) noexcept {
  return a == b;
}

bool ruleApplies(const Rule& r, const Request& q) {
  switch (r.scope) {
    case Scope::Global:
      break;
    case Scope::Project:
      if (r.scopeId != q.projectId) {
        return false;
      }
      break;
    case Scope::Agent:
      if (q.agentId.empty() || r.scopeId != q.agentId) {
        return false;
      }
      break;
    case Scope::Task:
      if (q.taskId.empty() || r.scopeId != q.taskId) {
        return false;
      }
      break;
  }
  return toolMatch(r.tool, q.tool) && (!r.risk || *r.risk == q.risk) && anyOf(r.paths, q.path, globMatch) &&
         anyOf(r.domains, q.domain, domainMatch) && anyOf(r.programs, q.program, exactMatch);
}

const std::optional<std::string>& targetOf(const Request& q) {
  return q.path ? q.path : q.domain ? q.domain : q.program;
}

bool grantApplies(const Grant& g, const Request& q) {
  if (g.tool != q.tool || g.risk != q.risk) {
    return false;
  }
  if (!g.target.empty()) {
    const auto& t = targetOf(q);
    if (!t || (q.path ? !isUnder(*t, g.target) : *t != g.target)) {
      return false;
    }
  }
  if (g.kind == Grant::Kind::Task) {
    return !q.taskId.empty() && g.scopeId == q.taskId;
  }
  return !q.agentId.empty() && g.scopeId == q.agentId && g.projectId == q.projectId;
}

Verdict defaultVerdict(const Request& q) {
  if (q.risk == RiskClass::Read) {
    return q.path ? Verdict{Decision::Allow, "default: read inside the workspace"}
                  : Verdict{Decision::Ask, "default: read without a workspace path"};
  }
  return {Decision::Ask, "default: " + std::string(tools::toString(q.risk)) + " needs approval"};
}

}  // namespace

std::vector<Rule> globalRulesFromJson(const nlohmann::json& rules) {
  std::vector<Rule> out;
  if (!rules.is_array()) {
    return out;
  }
  const auto strings = [](const nlohmann::json& r, const char* key) {
    std::vector<std::string> v;
    if (const auto it = r.find(key); it != r.end() && it->is_array()) {
      for (const auto& e : *it) {
        if (e.is_string()) {
          v.push_back(e.get<std::string>());
        }
      }
    }
    return v;
  };
  for (const auto& r : rules) {
    if (!r.is_object()) {
      continue;
    }
    const std::string decision = r.value("decision", "");
    Rule rule;
    rule.decision = decision == "allow" ? Decision::Allow : decision == "deny" ? Decision::Deny : Decision::Ask;
    if (decision != "allow" && decision != "deny" && decision != "ask") {
      continue;
    }
    rule.id = r.value("id", "config rule " + std::to_string(out.size() + 1));
    rule.tool = r.value("tool", "*");
    if (r.contains("risk")) {
      rule.risk = tools::riskClassFromString(r.value("risk", ""));
      if (!rule.risk) {
        continue;
      }
    }
    rule.paths = strings(r, "paths");
    rule.domains = strings(r, "domains");
    rule.programs = strings(r, "programs");
    out.push_back(std::move(rule));
  }
  return out;
}

std::string_view toString(Decision d) noexcept {
  return d == Decision::Allow ? "allow" : d == Decision::Ask ? "ask" : "deny";
}

Verdict decide(const Policy& policy, const std::vector<Grant>& grants, const Request& request) {
  if (request.path && std::none_of(policy.workspaceRoots.begin(), policy.workspaceRoots.end(),
                                   [&](const auto& root) { return isUnder(*request.path, root); })) {
    const bool readOnlyRoot = std::any_of(policy.readRoots.begin(), policy.readRoots.end(),
                                          [&](const auto& root) { return isUnder(*request.path, root); });
    if (!readOnlyRoot || request.risk != RiskClass::Read) {
      return {Decision::Deny, "path is outside the allowed roots"};
    }
  }

  // The narrowest scope with a matching rule decides; within it the most restrictive rule wins.
  const Rule* best = nullptr;
  for (const auto& r : policy.rules) {
    if (!ruleApplies(r, request)) {
      continue;
    }
    if (best == nullptr || r.scope > best->scope ||
        (r.scope == best->scope && severity(r.decision) > severity(best->decision))) {
      best = &r;
    }
  }
  Verdict v = best != nullptr ? Verdict{best->decision, "rule " + best->id} : defaultVerdict(request);

  // A user's grant answers an "ask"; it never overrides a deny.
  if (v.decision == Decision::Ask) {
    const auto g = std::find_if(grants.begin(), grants.end(), [&](const Grant& x) { return grantApplies(x, request); });
    if (g != grants.end()) {
      v = {Decision::Allow, g->kind == Grant::Kind::Task ? "granted for this task" : "granted for this agent"};
    }
  }

  if (request.tainted && tools::isSideEffect(request.risk) && v.decision == Decision::Allow &&
      !policy.trustTaintedContext) {
    v = {Decision::Ask, "context holds untrusted content (was: " + v.reason + ")"};
  }
  return v;
}

Verdict decideAll(const std::vector<const Policy*>& policies, const std::vector<Grant>& grants,
                  const Request& request) {
  if (policies.empty()) {
    return {Decision::Deny, "no policy"};
  }
  Verdict worst{Decision::Allow, {}};
  for (const Policy* p : policies) {
    Verdict v = decide(*p, grants, request);
    if (worst.reason.empty() || severity(v.decision) > severity(worst.decision)) {
      worst = std::move(v);
    }
  }
  return worst;
}

bool canGrantForAgent(RiskClass risk, bool sandboxed) noexcept {
  return risk != RiskClass::Delete && (risk != RiskClass::Execute || sandboxed);
}

bool globMatch(std::string_view pattern, std::string_view path) noexcept {
  if (pattern.empty()) {
    return path.empty();
  }
  if (pattern.substr(0, 2) == "**") {
    std::string_view rest = pattern.substr(2);
    if (!rest.empty() && rest.front() == '/') {
      rest.remove_prefix(1);
      // "**/" also matches zero segments.
      if (globMatch(rest, path)) {
        return true;
      }
    }
    for (std::size_t i = 0; i <= path.size(); ++i) {
      if (globMatch(rest, path.substr(i))) {
        return true;
      }
    }
    return false;
  }
  if (pattern.front() == '*') {
    for (std::size_t i = 0; i <= path.size(); ++i) {
      if (globMatch(pattern.substr(1), path.substr(i))) {
        return true;
      }
      if (i < path.size() && path[i] == '/') {
        break;
      }
    }
    return false;
  }
  if (path.empty()) {
    return false;
  }
  if (pattern.front() == '?' ? path.front() == '/' : pattern.front() != path.front()) {
    return false;
  }
  return globMatch(pattern.substr(1), path.substr(1));
}

bool domainMatch(std::string_view pattern, std::string_view host) noexcept {
  if (pattern.substr(0, 2) == "*.") {
    const std::string_view suffix = pattern.substr(1);  // ".example.com"
    return host.size() > suffix.size() && host.substr(host.size() - suffix.size()) == suffix;
  }
  return pattern == host;
}

bool isUnder(std::string_view path, std::string_view root) noexcept {
  while (root.size() > 1 && root.back() == '/') {
    root.remove_suffix(1);
  }
  if (path.substr(0, root.size()) != root) {
    return false;
  }
  return path.size() == root.size() || root == "/" || path[root.size()] == '/';
}

}  // namespace od::core::permissions
