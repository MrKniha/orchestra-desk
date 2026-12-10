#include "od/core/tools/ITool.hpp"

#include <algorithm>

namespace od::core::tools {

std::string modelToolName(const std::string& name) {
  std::string out = name;
  std::replace(out.begin(), out.end(), '.', '_');
  return out;
}

void ToolRegistry::add(std::unique_ptr<ITool> tool) {
  const std::string key = tool->name();
  tools_[key] = std::move(tool);
}

ITool* ToolRegistry::find(const std::string& nameOrModelName) const {
  if (const auto it = tools_.find(nameOrModelName); it != tools_.end()) {
    return it->second.get();
  }
  for (const auto& [name, tool] : tools_) {
    if (modelToolName(name) == nameOrModelName) {
      return tool.get();
    }
  }
  return nullptr;
}

std::vector<providers::ToolDefinition> ToolRegistry::definitions() const {
  std::vector<providers::ToolDefinition> out;
  for (const auto& [name, tool] : tools_) {
    out.push_back({modelToolName(name), tool->description(), tool->inputSchema()});
  }
  return out;
}

}  // namespace od::core::tools
