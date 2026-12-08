#include <sstream>
#include <string>

#include <nlohmann/json.hpp>

#include <gtest/gtest.h>

#include "od/core/audit/Audit.hpp"
#include "od/infra/db/AppSchema.hpp"
#include "od/infra/db/AuditRepository.hpp"

using od::core::audit::AuditEntry;
using namespace od::infra::db;

namespace {

AuditEntry entry(std::string project, std::string action, std::string target) {
  AuditEntry e;
  e.projectId = std::move(project);
  e.timeUs = 1'700'000'000'000'000;
  e.actor = "agent:a1";
  e.action = std::move(action);
  e.target = std::move(target);
  e.paramsJson = R"({"path":"a.txt"})";
  e.decision = "allow";
  e.decisionSource = "user";
  e.result = "ok";
  return e;
}

Database seeded() {
  auto db = Database::openInMemory();
  migrate(db, appMigrations());
  AuditRepository::append(db, entry("p1", "tool_call", "builtin:fs.write"));
  AuditRepository::append(db, entry("p2", "tool_call", "builtin:fs.read"));
  AuditRepository::append(db, entry("p1", "permission_decision", "builtin:fs.delete"));
  AuditRepository::append(db, entry("p1", "kill_switch", "project"));
  return db;
}

}  // namespace

TEST(AuditLog, ChainsPerProjectAndVerifies) {
  auto db = seeded();
  const auto p1 = AuditRepository::list(db, "p1");
  ASSERT_EQ(p1.size(), 3U);
  EXPECT_TRUE(p1[0].prevHash.empty());
  EXPECT_EQ(p1[1].prevHash, p1[0].hash);
  EXPECT_EQ(p1[2].prevHash, p1[1].hash);
  EXPECT_EQ(p1[0].hash.size(), 64U);
  EXPECT_TRUE(AuditRepository::verify(db, "p1").ok);
  EXPECT_TRUE(AuditRepository::verify(db, "p2").ok);
}

TEST(AuditLog, TableIsAppendOnly) {
  auto db = seeded();
  EXPECT_ANY_THROW(db.exec("UPDATE audit_log SET result = 'error' WHERE seq = 1"));
  EXPECT_ANY_THROW(db.exec("DELETE FROM audit_log WHERE seq = 1"));
}

TEST(AuditLog, DetectsTampering) {
  auto db = seeded();
  auto entries = AuditRepository::list(db, "p1");

  auto modified = entries;
  modified[1].target = "builtin:fs.read";
  auto r = od::core::audit::verifyChain(modified);
  EXPECT_FALSE(r.ok);
  EXPECT_EQ(r.brokenAtSeq, modified[1].seq);

  auto removed = entries;
  removed.erase(removed.begin() + 1);
  r = od::core::audit::verifyChain(removed);
  EXPECT_FALSE(r.ok);
  EXPECT_EQ(r.brokenAtSeq, entries[2].seq);

  auto rehashed = entries;  // recomputing one hash still breaks the next link
  rehashed[0].result = "error";
  rehashed[0].hash = rehashed[0].computeHash();
  EXPECT_FALSE(od::core::audit::verifyChain(rehashed).ok);

  // Tampering at the SQL level once the triggers are gone is caught as well.
  db.exec("DROP TRIGGER audit_no_update");
  db.exec("UPDATE audit_log SET params_json = '{}' WHERE seq = 3");
  EXPECT_FALSE(AuditRepository::verify(db, "p1").ok);
}

TEST(AuditLog, CanonicalFormCannotBeForgedBySeparators) {
  AuditEntry a = entry("p", "x", "a;b");
  AuditEntry b = entry("p", "x;a", "b");
  b.target = "b";
  a.action = "x";
  EXPECT_NE(a.canonical(), b.canonical());
}

TEST(AuditLog, ExportsJsonLines) {
  auto db = seeded();
  std::ostringstream out;
  AuditRepository::exportJsonl(db, "p1", out);
  std::istringstream in(out.str());
  std::string line;
  int n = 0;
  std::string prev;
  while (std::getline(in, line)) {
    const auto j = nlohmann::json::parse(line);
    EXPECT_EQ(j.at("prev_hash").get<std::string>(), prev);
    prev = j.at("hash").get<std::string>();
    ++n;
  }
  EXPECT_EQ(n, 3);
}
