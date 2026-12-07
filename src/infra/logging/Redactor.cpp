#include "od/infra/logging/Redactor.hpp"

#include <algorithm>

namespace od::infra::logging {
namespace {

constexpr auto kFlags = std::regex::ECMAScript | std::regex::icase | std::regex::optimize;

}  // namespace

// shortcut: std::regex is slow on large inputs; switch to a hand-written scanner if profiling (M10) flags it.
Redactor::Redactor(std::vector<std::string> knownSecrets) : knownSecrets_(std::move(knownSecrets)) {
  const std::string mask{kMask};
  // Order matters: header/key-value rules first keep their prefix, token-shape rules catch the rest.
  rules_.push_back(
      {std::regex(R"re((\bauthorization"?\s*[:=]\s*"?(?:bearer|basic|token)\s+)[^\s",}]+)re", kFlags), "$1" + mask});
  rules_.push_back(
      {std::regex(R"re((\bauthorization"?\s*[:=]\s*"?)(?!bearer\s|basic\s|token\s|\[REDACTED)[^\s",}]+)re", kFlags),
       "$1" + mask});
  rules_.push_back(
      {std::regex(R"re(("?\b(?:x-api-key|api[_-]?key|access[_-]?token|refresh[_-]?token|id[_-]?token|token|)re"
                  R"re(password|passwd|pwd|secret|client[_-]?secret)"?\s*[:=]\s*"?)[^\s"',}&]+)re",
                  kFlags),
       "$1" + mask});
  rules_.push_back({std::regex(R"re(\bbearer\s+[A-Za-z0-9._~+/=-]{8,})re", kFlags), "Bearer " + mask});
  rules_.push_back({std::regex(R"re(\bsk-(?:ant-|proj-)?[A-Za-z0-9_-]{16,})re", kFlags), mask});
  rules_.push_back({std::regex(R"re(\b(?:ghp|gho|ghu|ghs|ghr)_[A-Za-z0-9]{20,})re", kFlags), mask});
  rules_.push_back({std::regex(R"re(\bgithub_pat_[A-Za-z0-9_]{20,})re", kFlags), mask});
  rules_.push_back({std::regex(R"re(\bAKIA[0-9A-Z]{16}\b)re", std::regex::ECMAScript), mask});
  rules_.push_back({std::regex(R"re(\bxox[abprs]-[A-Za-z0-9-]{10,})re", kFlags), mask});

  // Drop empty literals and match longest first so a secret containing another is fully masked.
  std::erase_if(knownSecrets_, [](const std::string& s) { return s.empty(); });
  std::ranges::sort(knownSecrets_, [](const auto& a, const auto& b) { return a.size() > b.size(); });
}

std::string Redactor::redact(std::string_view text) const {
  std::string out{text};
  for (const auto& secret : knownSecrets_) {
    for (auto pos = out.find(secret); pos != std::string::npos; pos = out.find(secret, pos + kMask.size())) {
      out.replace(pos, secret.size(), kMask);
    }
  }
  for (const auto& rule : rules_) {
    out = std::regex_replace(out, rule.pattern, rule.replacement);
  }
  return out;
}

}  // namespace od::infra::logging
