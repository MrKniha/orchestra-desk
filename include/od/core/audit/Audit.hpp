#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace od::core::audit {

// One append-only audit record (spec 11.4). Each record's hash covers its fields and the previous hash, so editing,
// removing or reordering any record breaks every later hash.
struct AuditEntry {
  std::int64_t seq = 0;        // storage order
  std::string projectId;       // "global" outside projects
  std::int64_t timeUs = 0;     // wall clock, microseconds since epoch
  std::string actor;           // "user", "agent:<id>", "system"
  std::string action;          // e.g. tool_call, permission_decision, kill_switch, policy_change
  std::string target;          // tool, path, URL, command
  std::string paramsJson;      // redacted before hashing
  std::string decision;        // allow | deny | ask | ""
  std::string decisionSource;  // rule id, grant, user, default
  std::string result;          // ok | error: … | cancelled
  std::string prevHash;        // hex SHA-256; empty for the first record of a project
  std::string hash;            // hex SHA-256 of the canonical form below

  // Length-prefixed fields, so no value can imitate a separator.
  [[nodiscard]] std::string canonical() const;
  [[nodiscard]] std::string computeHash() const;
};

struct VerifyResult {
  bool ok = true;
  std::optional<std::int64_t> brokenAtSeq;  // first record that does not match
  std::string problem;
};

// Checks one project's chain, ordered by seq (spec 11.4 AuditVerifier).
[[nodiscard]] VerifyResult verifyChain(const std::vector<AuditEntry>& entries);

}  // namespace od::core::audit
