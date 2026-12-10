#pragma once

#include <memory>
#include <mutex>
#include <string>

#include <QPointer>

#include "od/core/mcp/McpConnection.hpp"
#include "od/core/tools/ITool.hpp"
#include "od/core/util/Inbox.hpp"

namespace od::core::mcp {

// What the GUI thread knows about one MCP tool; read by prepare/execute on worker threads.
struct McpToolState {
  mutable std::mutex mutex;
  McpTool tool;
  bool present = false;  // in the server's current catalog and the server is connected
  bool trusted = false;
  std::size_t maxResponseBytes = 10U * 1024U * 1024U;
  // The fingerprint the user approved; a different one means the description changed (spec 8.4, rug pull).
  std::string approvedFingerprint;
  QPointer<McpConnection> connection;  // read on the GUI thread only
};

// "Model name" of an MCP tool: mcp__<server>__<tool>, sanitized to [a-zA-Z0-9_-] and at most 64 characters.
[[nodiscard]] std::string mcpModelName(const std::string& server, const std::string& tool);

// Converts a tools/call result into what the model and the timeline see. MCP output is always untrusted.
[[nodiscard]] tools::ToolResult toToolResult(const nlohmann::json& result, std::size_t maxBytes);

// One server tool behind the common tool pipeline. Calls go through the connection on the GUI thread.
class McpToolAdapter final : public tools::ITool {
 public:
  // `gui` runs closures on the thread that owns the connections.
  McpToolAdapter(std::string server, std::string toolName, std::shared_ptr<McpToolState> state,
                 util::Inbox::Address gui);

  [[nodiscard]] std::string name() const override { return toolName_; }
  [[nodiscard]] std::string source() const override { return "mcp:" + server_; }
  [[nodiscard]] std::string modelName() const override { return mcpModelName(server_, toolName_); }
  [[nodiscard]] bool offered() const override;
  [[nodiscard]] std::string description() const override;
  [[nodiscard]] nlohmann::json inputSchema() const override;
  [[nodiscard]] tools::PreparedCall prepare(const tools::ToolContext& context,
                                            const nlohmann::json& args) const override;
  [[nodiscard]] tools::ToolResult execute(const tools::ToolContext& context, const nlohmann::json& args,
                                          const tools::PreparedCall& prepared) override;

 private:
  std::string server_;
  std::string toolName_;
  std::shared_ptr<McpToolState> state_;
  util::Inbox::Address gui_;
};

}  // namespace od::core::mcp
