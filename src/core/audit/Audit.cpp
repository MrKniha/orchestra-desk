#include "od/core/audit/Audit.hpp"

#include <QByteArray>
#include <QCryptographicHash>

namespace od::core::audit {
namespace {

void field(std::string& out, const std::string& value) {
  out += std::to_string(value.size());
  out += ':';
  out += value;
  out += ';';
}

}  // namespace

std::string AuditEntry::canonical() const {
  std::string out = "od-audit-v1;";
  field(out, projectId);
  field(out, std::to_string(timeUs));
  field(out, actor);
  field(out, action);
  field(out, target);
  field(out, paramsJson);
  field(out, decision);
  field(out, decisionSource);
  field(out, result);
  field(out, prevHash);
  return out;
}

std::string AuditEntry::computeHash() const {
  const std::string c = canonical();
  return QCryptographicHash::hash(QByteArray::fromRawData(c.data(), static_cast<qsizetype>(c.size())),
                                  QCryptographicHash::Sha256)
      .toHex()
      .toStdString();
}

VerifyResult verifyChain(const std::vector<AuditEntry>& entries) {
  std::string prev;
  for (const auto& e : entries) {
    if (e.prevHash != prev) {
      return {false, e.seq, "previous-hash link is broken (record removed, inserted or reordered)"};
    }
    if (e.computeHash() != e.hash) {
      return {false, e.seq, "record content does not match its hash (record modified)"};
    }
    prev = e.hash;
  }
  return {};
}

}  // namespace od::core::audit
