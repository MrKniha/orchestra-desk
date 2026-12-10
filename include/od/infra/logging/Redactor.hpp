#pragma once

#include <regex>
#include <string>
#include <string_view>
#include <vector>

namespace od::infra::logging {

// Removes secrets from text before it reaches logs, events, audit or exports (spec 6.3, 11.7).
// Immutable after construction, so one instance can be shared across threads.
class Redactor {
 public:
  static constexpr std::string_view kMask = "[REDACTED]";

  // knownSecrets: literal values (e.g. keys loaded from the keychain) that must never appear.
  explicit Redactor(std::vector<std::string> knownSecrets = {});

  [[nodiscard]] std::string redact(std::string_view text) const;

 private:
  struct Rule {
    std::regex pattern;
    std::string replacement;
    std::vector<std::string> triggers;  // lowercase; the regex runs only when the text contains one of them
  };
  std::vector<Rule> rules_;
  std::vector<std::string> knownSecrets_;
};

}  // namespace od::infra::logging
