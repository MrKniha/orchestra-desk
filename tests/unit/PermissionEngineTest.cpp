#include <nlohmann/json.hpp>

#include <gtest/gtest.h>

#include "od/core/permissions/Permission.hpp"

using namespace od::core::permissions;

namespace {

Policy workspace() {
  Policy p;
  p.workspaceRoots = {"/ws/proj"};
  return p;
}

Request req(std::string tool, RiskClass risk, std::optional<std::string> path = std::nullopt) {
  Request r;
  r.tool = std::move(tool);
  r.risk = risk;
  r.path = std::move(path);
  r.projectId = "p1";
  r.agentId = "a1";
  r.taskId = "t1";
  return r;
}

}  // namespace

TEST(PermissionEngine, DefaultsFollowTheSpec) {
  const Policy p = workspace();
  EXPECT_EQ(decide(p, {}, req("builtin:fs.read", RiskClass::Read, "/ws/proj/a.txt")).decision, Decision::Allow);
  EXPECT_EQ(decide(p, {}, req("builtin:fs.write", RiskClass::Write, "/ws/proj/a.txt")).decision, Decision::Ask);
  EXPECT_EQ(decide(p, {}, req("builtin:fs.delete", RiskClass::Delete, "/ws/proj/a.txt")).decision, Decision::Ask);
  EXPECT_EQ(decide(p, {}, req("builtin:process.run", RiskClass::Execute)).decision, Decision::Ask);
  EXPECT_EQ(decide(p, {}, req("builtin:net.fetch", RiskClass::Network)).decision, Decision::Ask);
  EXPECT_EQ(decide(p, {}, req("mcp:x:y", RiskClass::Read)).decision, Decision::Ask);
}

TEST(PermissionEngine, PathsOutsideRootsAreDenied) {
  const Policy p = workspace();
  EXPECT_EQ(decide(p, {}, req("builtin:fs.read", RiskClass::Read, "/ws/project2/a")).decision, Decision::Deny);
  EXPECT_EQ(decide(p, {}, req("builtin:fs.read", RiskClass::Read, "/etc/passwd")).decision, Decision::Deny);
  EXPECT_EQ(decide(p, {}, req("builtin:fs.read", RiskClass::Read, "/ws/proj")).decision, Decision::Allow);
  Policy none;
  EXPECT_EQ(decide(none, {}, req("builtin:fs.read", RiskClass::Read, "/ws/proj/a")).decision, Decision::Deny);
}

TEST(PermissionEngine, NarrowerScopeWinsAndDenyWinsWithinScope) {
  Policy p = workspace();
  p.rules.push_back({.id = "g-allow-write", .tool = "builtin:fs.write", .decision = Decision::Allow});
  p.rules.push_back(
      {.id = "p-ask", .scope = Scope::Project, .scopeId = "p1", .tool = "builtin:fs.write", .decision = Decision::Ask});
  p.rules.push_back({.id = "t-allow-docs",
                     .scope = Scope::Task,
                     .scopeId = "t1",
                     .tool = "builtin:fs.write",
                     .paths = {"/ws/proj/docs/**"},
                     .decision = Decision::Allow});
  p.rules.push_back({.id = "t-deny-secret",
                     .scope = Scope::Task,
                     .scopeId = "t1",
                     .tool = "builtin:*",
                     .paths = {"/ws/proj/docs/*.key"},
                     .decision = Decision::Deny});

  auto v = decide(p, {}, req("builtin:fs.write", RiskClass::Write, "/ws/proj/docs/a/b.md"));
  EXPECT_EQ(v, (Verdict{Decision::Allow, "rule t-allow-docs"}));
  v = decide(p, {}, req("builtin:fs.write", RiskClass::Write, "/ws/proj/docs/x.key"));
  EXPECT_EQ(v.decision, Decision::Deny);
  EXPECT_EQ(v.reason, "rule t-deny-secret");
  v = decide(p, {}, req("builtin:fs.write", RiskClass::Write, "/ws/proj/src/x.cpp"));
  EXPECT_EQ(v.reason, "rule p-ask");

  auto other = req("builtin:fs.write", RiskClass::Write, "/ws/proj/docs/a.md");
  other.taskId = "t2";
  EXPECT_EQ(decide(p, {}, other).reason, "rule p-ask");
}

TEST(PermissionEngine, DomainAndProgramConstraints) {
  Policy p = workspace();
  p.rules.push_back(
      {.id = "docs", .tool = "builtin:net.fetch", .domains = {"*.qt.io", "qt.io"}, .decision = Decision::Allow});
  p.rules.push_back({.id = "git", .tool = "builtin:process.run", .programs = {"git"}, .decision = Decision::Allow});
  auto net = req("builtin:net.fetch", RiskClass::Network);
  net.domain = "doc.qt.io";
  EXPECT_EQ(decide(p, {}, net).decision, Decision::Allow);
  net.domain = "evilqt.io";
  EXPECT_EQ(decide(p, {}, net).decision, Decision::Ask);
  net.domain.reset();  // a rule with domains never matches a request without one
  EXPECT_EQ(decide(p, {}, net).decision, Decision::Ask);

  auto run = req("builtin:process.run", RiskClass::Execute);
  run.program = "git";
  EXPECT_EQ(decide(p, {}, run).decision, Decision::Allow);
  run.program = "git-evil";
  EXPECT_EQ(decide(p, {}, run).decision, Decision::Ask);
}

TEST(PermissionEngine, GrantsAnswerAskButNeverDeny) {
  Policy p = workspace();
  p.rules.push_back({.id = "no-delete", .tool = "builtin:fs.delete", .decision = Decision::Deny});
  const std::vector<Grant> grants{
      {.kind = Grant::Kind::Task,
       .scopeId = "t1",
       .tool = "builtin:fs.write",
       .risk = RiskClass::Write,
       .target = "/ws/proj/out"},
      {.kind = Grant::Kind::Task, .scopeId = "t1", .tool = "builtin:fs.delete", .risk = RiskClass::Delete},
  };
  EXPECT_EQ(decide(p, grants, req("builtin:fs.write", RiskClass::Write, "/ws/proj/out/a.txt")).decision,
            Decision::Allow);
  EXPECT_EQ(decide(p, grants, req("builtin:fs.write", RiskClass::Write, "/ws/proj/outside.txt")).decision,
            Decision::Ask);
  EXPECT_EQ(decide(p, grants, req("builtin:fs.delete", RiskClass::Delete, "/ws/proj/out/a.txt")).decision,
            Decision::Deny);
  auto otherTask = req("builtin:fs.write", RiskClass::Write, "/ws/proj/out/a.txt");
  otherTask.taskId = "t2";
  EXPECT_EQ(decide(p, grants, otherTask).decision, Decision::Ask);
}

TEST(PermissionEngine, AgentGrantsStayWithTheirAgentAndProject) {
  const Policy p = workspace();
  const std::vector<Grant> grants{{.kind = Grant::Kind::AgentInProject,
                                   .scopeId = "a1",
                                   .projectId = "p1",
                                   .tool = "builtin:fs.write",
                                   .risk = RiskClass::Write}};
  auto r = req("builtin:fs.write", RiskClass::Write, "/ws/proj/a.txt");
  EXPECT_EQ(decide(p, grants, r).decision, Decision::Allow);
  r.agentId = "a1-sub";  // subagents do not inherit "allow for agent"
  EXPECT_EQ(decide(p, grants, r).decision, Decision::Ask);
  r.agentId = "a1";
  r.projectId = "p2";
  EXPECT_EQ(decide(p, grants, r).decision, Decision::Ask);
}

TEST(PermissionEngine, TaintForcesAskForSideEffects) {
  Policy p = workspace();
  p.rules.push_back({.id = "allow-write", .tool = "builtin:fs.write", .decision = Decision::Allow});
  auto w = req("builtin:fs.write", RiskClass::Write, "/ws/proj/a.txt");
  w.tainted = true;
  const auto v = decide(p, {}, w);
  EXPECT_EQ(v.decision, Decision::Ask);
  EXPECT_NE(v.reason.find("untrusted"), std::string::npos);

  auto r = req("builtin:fs.read", RiskClass::Read, "/ws/proj/a.txt");
  r.tainted = true;
  EXPECT_EQ(decide(p, {}, r).decision, Decision::Allow);  // reads stay allowed

  p.trustTaintedContext = true;
  EXPECT_EQ(decide(p, {}, w).decision, Decision::Allow);
}

TEST(PermissionEngine, InheritanceIsAnIntersection) {
  Policy parent = workspace();
  parent.rules.push_back({.id = "parent-write", .tool = "builtin:fs.write", .decision = Decision::Allow});
  Policy handoff = workspace();
  handoff.rules.push_back({.id = "handoff-read-only", .tool = "builtin:fs.write", .decision = Decision::Deny});
  Policy project = workspace();
  project.rules.push_back({.id = "project-write", .tool = "builtin:fs.write", .decision = Decision::Allow});
  const auto w = req("builtin:fs.write", RiskClass::Write, "/ws/proj/a.txt");
  EXPECT_EQ(decideAll({&parent, &project}, {}, w).decision, Decision::Allow);
  const auto v = decideAll({&parent, &handoff, &project}, {}, w);
  EXPECT_EQ(v, (Verdict{Decision::Deny, "rule handoff-read-only"}));
  EXPECT_EQ(decideAll({}, {}, w).decision, Decision::Deny);
}

TEST(PermissionEngine, AgentGrantLimits) {
  EXPECT_TRUE(canGrantForAgent(RiskClass::Write, false));
  EXPECT_FALSE(canGrantForAgent(RiskClass::Delete, true));
  EXPECT_FALSE(canGrantForAgent(RiskClass::Execute, false));
  EXPECT_TRUE(canGrantForAgent(RiskClass::Execute, true));
}

TEST(PermissionEngine, GlobDomainAndRootMatching) {
  EXPECT_TRUE(globMatch("/ws/*.md", "/ws/a.md"));
  EXPECT_FALSE(globMatch("/ws/*.md", "/ws/d/a.md"));
  EXPECT_TRUE(globMatch("/ws/**/*.md", "/ws/a.md"));
  EXPECT_TRUE(globMatch("/ws/**/*.md", "/ws/d/e/a.md"));
  EXPECT_TRUE(globMatch("/ws/**", "/ws/d/e"));
  EXPECT_TRUE(globMatch("/ws/a?.md", "/ws/ab.md"));
  EXPECT_FALSE(globMatch("/ws/a?b", "/ws/a/b"));
  EXPECT_FALSE(domainMatch("*.example.com", "example.com"));
  EXPECT_TRUE(domainMatch("*.example.com", "a.b.example.com"));
  EXPECT_FALSE(domainMatch("*.example.com", "badexample.com"));
  EXPECT_TRUE(isUnder("/ws/proj/a", "/ws/proj/"));
  EXPECT_FALSE(isUnder("/ws/projX", "/ws/proj"));
  EXPECT_TRUE(isUnder("C:/ws/a", "C:/"));
  EXPECT_TRUE(isUnder("/a", "/"));
}

TEST(PermissionConfig, ParsesGlobalRules) {
  const auto rules = globalRulesFromJson(nlohmann::json::parse(R"([
    {"id": "no-rm", "tool": "builtin:fs.delete", "decision": "deny"},
    {"risk": "network", "domains": ["*.example.com"], "decision": "allow"},
    {"risk": "teleport", "decision": "allow"},
    {"decision": "maybe"},
    42
  ])"));
  ASSERT_EQ(rules.size(), 2U);
  EXPECT_EQ(rules[0].id, "no-rm");
  EXPECT_EQ(rules[0].tool, "builtin:fs.delete");
  EXPECT_EQ(rules[0].decision, Decision::Deny);
  EXPECT_EQ(rules[1].risk, RiskClass::Network);
  EXPECT_EQ(rules[1].domains, std::vector<std::string>{"*.example.com"});
  EXPECT_EQ(rules[1].decision, Decision::Allow);
  EXPECT_TRUE(globalRulesFromJson(nlohmann::json::object()).empty());
}
