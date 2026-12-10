#pragma once

#include <functional>
#include <string>

#include "od/core/tools/ITool.hpp"

namespace od::infra::sandbox {
class ISandbox;
}

namespace od::infra::skills {

class SkillStore;

struct SkillToolsConfig {
  SkillStore* store = nullptr;
  sandbox::ISandbox* sandbox = nullptr;  // scripts never run unconfined (spec 7.3)
  // Called after each load, read or run: skill name, action (load | read_file | run_script), detail.
  std::function<void(const std::string&, const std::string&, const std::string&)> used;
};

// skill.load, skill.read_file, skill.run_script (spec 7.3, progressive disclosure).
void registerSkillTools(core::tools::ToolRegistry& registry, const SkillToolsConfig& config);

// "Available skills" text for the system prompt: name and description of each enabled, usable skill.
[[nodiscard]] std::string skillCatalog(const SkillStore& store);

}  // namespace od::infra::skills
