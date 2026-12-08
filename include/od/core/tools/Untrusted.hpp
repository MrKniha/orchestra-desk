#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace od::core::tools {

// Spec 11.6: instructions and data stay apart in the model's context.

// The fixed security section the app puts in every system prompt that offers tools. Agents cannot change it.
[[nodiscard]] std::string_view securityRules() noexcept;

// Wraps a tool result as data with its provenance. A closing tag inside the text is defused so the text cannot end
// the block early.
[[nodiscard]] std::string wrapAsData(std::string_view source, std::string_view text, bool untrusted);

// Heuristic signals of prompt injection (spec 11.6 point 4): phrases that try to override instructions or roles,
// hidden Unicode, data: URLs. Returns one short label per kind found. A helper signal only, never a guarantee.
[[nodiscard]] std::vector<std::string> injectionSignals(std::string_view text);

}  // namespace od::core::tools
