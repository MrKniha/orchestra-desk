#include "od/infra/db/AuditRepository.hpp"

#include <nlohmann/json.hpp>

namespace od::infra::db {

using core::audit::AuditEntry;

AuditEntry AuditRepository::append(Database& db, AuditEntry e) {
  auto last = db.prepare("SELECT hash FROM audit_log WHERE project_id = ? ORDER BY seq DESC LIMIT 1");
  last.bind(1, e.projectId);
  e.prevHash = last.step() ? last.text(0) : std::string();
  e.hash = e.computeHash();
  auto st = db.prepare(
      "INSERT INTO audit_log(project_id, time_us, actor, action, target, params_json, decision, decision_source,"
      " result, prev_hash, hash) VALUES(?,?,?,?,?,?,?,?,?,?,?)");
  st.bind(1, e.projectId)
      .bind(2, e.timeUs)
      .bind(3, e.actor)
      .bind(4, e.action)
      .bind(5, e.target)
      .bind(6, e.paramsJson)
      .bind(7, e.decision)
      .bind(8, e.decisionSource)
      .bind(9, e.result)
      .bind(10, e.prevHash)
      .bind(11, e.hash)
      .run();
  e.seq = db.lastInsertRowId();
  return e;
}

std::vector<AuditEntry> AuditRepository::list(Database& db, const std::string& projectId) {
  auto st = db.prepare(
      "SELECT seq, project_id, time_us, actor, action, target, params_json, decision, decision_source, result,"
      " prev_hash, hash FROM audit_log WHERE project_id = ? ORDER BY seq");
  st.bind(1, projectId);
  std::vector<AuditEntry> out;
  while (st.step()) {
    AuditEntry e;
    e.seq = st.int64(0);
    e.projectId = st.text(1);
    e.timeUs = st.int64(2);
    e.actor = st.text(3);
    e.action = st.text(4);
    e.target = st.text(5);
    e.paramsJson = st.text(6);
    e.decision = st.text(7);
    e.decisionSource = st.text(8);
    e.result = st.text(9);
    e.prevHash = st.text(10);
    e.hash = st.text(11);
    out.push_back(std::move(e));
  }
  return out;
}

core::audit::VerifyResult AuditRepository::verify(Database& db, const std::string& projectId) {
  return core::audit::verifyChain(list(db, projectId));
}

void AuditRepository::exportJsonl(Database& db, const std::string& projectId, std::ostream& out) {
  for (const auto& e : list(db, projectId)) {
    const nlohmann::json j{{"seq", e.seq},
                           {"project_id", e.projectId},
                           {"time_us", e.timeUs},
                           {"actor", e.actor},
                           {"action", e.action},
                           {"target", e.target},
                           {"params_json", e.paramsJson},
                           {"decision", e.decision},
                           {"decision_source", e.decisionSource},
                           {"result", e.result},
                           {"prev_hash", e.prevHash},
                           {"hash", e.hash}};
    out << j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) << '\n';
  }
}

}  // namespace od::infra::db
