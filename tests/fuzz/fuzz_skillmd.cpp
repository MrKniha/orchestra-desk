// Fuzz target: SKILL.md parser (YAML front matter + schema). Invariant: never throws; a parse that succeeds yields
// a name that passes the schema's pattern.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string_view>

#include "od/core/skills/Skill.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const std::string_view text(reinterpret_cast<const char*>(data), size);
  const auto s = od::core::skills::parseSkillMd(text);
  if (s.ok() && (s.manifest.name.empty() || s.manifest.name.size() > 64)) {
    std::abort();
  }
  return 0;
}
