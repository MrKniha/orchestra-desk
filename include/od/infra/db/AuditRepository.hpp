#pragma once

#include <ostream>
#include <string>
#include <vector>

#include "od/core/audit/Audit.hpp"
#include "od/infra/db/Database.hpp"

namespace od::infra::db {

// SQL for audit_log. Appends must run on the DB writer thread so the chain has one writer.
class AuditRepository {
 public:
  // Links the entry to the project's last record, computes its hash and inserts it. Returns the stored entry.
  static core::audit::AuditEntry append(Database& db, core::audit::AuditEntry entry);
  // Oldest first.
  [[nodiscard]] static std::vector<core::audit::AuditEntry> list(Database& db, const std::string& projectId);
  [[nodiscard]] static core::audit::VerifyResult verify(Database& db, const std::string& projectId);
  // One JSON object per line, oldest first, with seq, hashes and all fields.
  static void exportJsonl(Database& db, const std::string& projectId, std::ostream& out);
};

}  // namespace od::infra::db
