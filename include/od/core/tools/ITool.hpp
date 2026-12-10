#pragma once

#include <atomic>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "od/core/permissions/Permission.hpp"
#include "od/core/providers/Provider.hpp"
#include "od/core/tools/Tool.hpp"

namespace od::core::tools {

// Where and for whom a tool runs.
struct ToolContext {
  std::vector<std::filesystem::path> roots;  // workspace roots; the first is the working directory
  std::filesystem::path backupDir;           // copies before overwrite/delete (spec 11.2)
  std::string projectId = "global";
  std::string agentId;
  std::string taskId;
  const std::atomic<bool>* cancel = nullptr;
};

// The result of checking a call before asking for permission: what it targets and what it would do.
struct PreparedCall {
  std::string error;  // invalid arguments or target: the call fails without asking
  RiskClass risk = RiskClass::Read;
  std::optional<std::string> path;  // resolved, '/'-separated
  std::optional<std::string> domain;
  std::optional<std::string> program;
  std::string summary;                                // one line for the timeline and the dialog
  nlohmann::json preview = nlohmann::json::object();  // diff, file list, exact command, URL (spec 5.10.2)
  bool sandboxed = false;                             // execute runs in the OS sandbox
  // Ask even when a rule or grant allows (untrusted MCP servers, a tool whose description changed).
  bool alwaysAsk = false;
  std::string askReason;
};

class ITool {
 public:
  virtual ~ITool() = default;
  [[nodiscard]] virtual std::string name() const = 0;                     // e.g. fs.write
  [[nodiscard]] virtual std::string source() const { return "builtin"; }  // builtin, mcp:<server>, skill:<name>
  // Name offered to the model: [a-zA-Z0-9_-], at most 64 characters.
  [[nodiscard]] virtual std::string modelName() const;
  // False while the tool cannot be used (its MCP server is disconnected); it is then not offered to models.
  [[nodiscard]] virtual bool offered() const { return true; }
  [[nodiscard]] virtual std::string description() const = 0;
  [[nodiscard]] virtual nlohmann::json inputSchema() const = 0;
  // Validates arguments and resolves targets. Read-only; may run on a worker thread.
  [[nodiscard]] virtual PreparedCall prepare(const ToolContext& context, const nlohmann::json& args) const = 0;
  // Does the work. Runs on a worker thread, only after permission was granted.
  [[nodiscard]] virtual ToolResult execute(const ToolContext& context, const nlohmann::json& args,
                                           const PreparedCall& prepared) = 0;
  // Tools that coordinate state owned by the GUI thread (orchestrator tools, M8) run there instead of on a worker
  // and answer later through `done`. Default: false, execute() runs on a worker thread.
  [[nodiscard]] virtual bool isAsync() const { return false; }
  virtual void executeAsync(const ToolContext& /*context*/, const nlohmann::json& /*args*/,
                            const PreparedCall& /*prepared*/, std::function<void(ToolResult)> done) {
    done(ToolResult{false, "not an asynchronous tool", nlohmann::json::object(), false});
  }
};

// Model APIs allow only [a-zA-Z0-9_-] in tool names, so "fs.read" is offered as "fs_read".
[[nodiscard]] std::string modelToolName(const std::string& name);

class ToolRegistry {
 public:
  void add(std::unique_ptr<ITool> tool);
  // Accepts "source:name", the plain name (builtin first) or the model's spelling.
  [[nodiscard]] ITool* find(const std::string& nameOrModelName) const;
  [[nodiscard]] std::vector<providers::ToolDefinition> definitions() const;
  // Only the tools `include` accepts (a project offers only its MCP servers and skills).
  [[nodiscard]] std::vector<providers::ToolDefinition> definitions(
      const std::function<bool(const ITool&)>& include) const;

 private:
  std::map<std::string, std::unique_ptr<ITool>> tools_;
};

}  // namespace od::core::tools
