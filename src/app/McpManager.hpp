#pragma once

#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <QObject>

#include "od/core/config/SecretStore.hpp"
#include "od/core/events/EventBus.hpp"
#include "od/core/mcp/McpConnection.hpp"
#include "od/core/mcp/McpTools.hpp"
#include "od/core/tools/ITool.hpp"

namespace od::app {

// One line of the MCP log tab (spec 8.3).
struct McpLogEntry {
  std::int64_t timeMs = 0;
  bool outgoing = false;
  std::string kind;  // request | response | notification | error | stderr
  std::string method;
  std::string text;  // JSON or a stderr line
  std::optional<std::int64_t> latencyMs;
};

// Server configs to McpConnection objects, their tools to the tool registry, their traffic to the timeline
// (spec 8). Lives on the GUI thread.
class McpManager final : public QObject {
  Q_OBJECT

 public:
  struct Deps {
    core::events::EventBus* bus = nullptr;
    core::tools::ToolRegistry* tools = nullptr;
    core::config::ISecretStore* secrets = nullptr;
    std::function<core::mcp::TransportFactory(const core::mcp::McpServerConfig&)> factoryFor;
    std::filesystem::path stateDir;  // approved.json lives here
    core::mcp::McpConnection::Options connectionOptions{};
  };
  struct ServerView {
    core::mcp::McpServerConfig config;
    core::mcp::McpConnection::State state = core::mcp::McpConnection::State::Disconnected;
    std::string error;
    std::string command;  // exact command or URL
    int tools = 0;
    int resources = 0;
    int prompts = 0;
    std::vector<std::string> changedTools;  // descriptions changed since approval (rug pull warning)
  };

  explicit McpManager(Deps deps, QObject* parent = nullptr);
  ~McpManager() override;

  // Replaces the server list from `mcp` config (servers + defaults). Connects enabled servers unless `connect` is
  // false.
  void configure(const nlohmann::json& mcpConfig, bool connect);
  void setRoots(std::vector<std::string> roots);
  void setWorkspace(std::string folder) { workspace_ = std::move(folder); }  // for stdio servers started later
  void reconnect(const std::string& server);
  void disconnect(const std::string& server);
  void disconnectAll();
  // Accepts the current tool descriptions of a server (after a change warning).
  void approveChanges(const std::string& server);

  [[nodiscard]] std::vector<ServerView> servers() const;
  [[nodiscard]] core::mcp::McpConnection* connection(const std::string& server) const;
  [[nodiscard]] const std::deque<McpLogEntry>& log(const std::string& server) const;
  [[nodiscard]] int connectedCount() const;
  [[nodiscard]] int serverCount() const { return static_cast<int>(servers_.size()); }

  // Parses one server object from config. Errors are returned as text.
  static std::optional<core::mcp::McpServerConfig> parseServer(const nlohmann::json& j, const nlohmann::json& defaults,
                                                               std::string& error);
  // Converts Claude Desktop's {"mcpServers": {...}} into this app's server objects, all untrusted (spec 8.3).
  static nlohmann::json importClaudeDesktop(const nlohmann::json& doc, std::vector<std::string>& problems);

 signals:
  void serversChanged();
  void logAppended(const QString& server);

 private:
  struct Server;
  void start(Server& s);
  void onCatalog(Server& s);
  void onTraffic(Server& s, const core::mcp::McpTraffic& t);
  void appendLog(Server& s, McpLogEntry e);
  void saveApprovals() const;
  void resolveSecrets(core::mcp::McpServerConfig config,
                      std::function<void(core::mcp::McpServerConfig, std::string)> done);

  Deps deps_;
  std::map<std::string, std::unique_ptr<Server>> servers_;
  // Adapters stay registered for the life of the app (the registry has no remove), so their state outlives servers.
  std::map<std::string, std::shared_ptr<core::mcp::McpToolState>> toolStates_;  // "server/tool"
  std::map<std::string, std::map<std::string, std::string>> approved_;          // server → tool → fingerprint
  std::vector<std::string> roots_;
  std::string workspace_;
};

}  // namespace od::app
