#pragma once

#include <string>
#include <string_view>

namespace od::core::tools {

struct DiffResult {
  std::string unified;  // unified diff with `context` lines around changes; empty when equal
  int added = 0;
  int removed = 0;
  bool truncated = false;  // inputs too different or too large: only a summary line, counts are lower bounds
};

// Line diff (Myers, O((n+m)·D)) for previews and the timeline (spec 5.7, 5.10).
[[nodiscard]] DiffResult unifiedDiff(std::string_view before, std::string_view after, std::string_view fromName,
                                     std::string_view toName, int context = 3);

}  // namespace od::core::tools
