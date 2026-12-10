#include "od/core/tools/ITool.hpp"

#include <algorithm>

namespace od::core::tools {

std::string modelToolName(const std::string& name) {
  std::string out = name;
  std::replace(out.begin(), out.end(), '.', '_');
  return out;
}

std::string ITool::modelName() const {
  return modelToolName(name());
}

void ToolRegistry::add(std::unique_ptr<ITool> tool) {
  const std::string key = tool->source() + ":" + tool->name();
  tools_[key] = std::move(tool);
}

ITool* ToolRegistry::find(const std::string& nameOrModelName) const {
  if (const auto it = tools_.find(nameOrModelName); it != tools_.end()) {
    return it->second.get();
  }
  if (const auto it = tools_.find("builtin:" + nameOrModelName); it != tools_.end()) {
    return it->second.get();
  }
  for (const auto& [key, tool] : tools_) {
    if (tool->name() == nameOrModelName || tool->modelName() == nameOrModelName) {
      return tool.get();
    }
  }
  return nullptr;
}

std::vector<providers::ToolDefinition> ToolRegistry::definitions() const {
  return definitions([](const ITool&) { return true; });
}

std::vector<providers::ToolDefinition> ToolRegistry::definitions(
    const std::function<bool(const ITool&)>& include) const {
  std::vector<providers::ToolDefinition> out;
  for (const auto& [key, tool] : tools_) {
    if (tool->offered() && include(*tool)) {
      out.push_back({tool->modelName(), tool->description(), tool->inputSchema()});
    }
  }
  return out;
}

}  // namespace od::core::tools
