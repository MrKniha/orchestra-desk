#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <QObject>
#include <QTimer>

#include "od/core/mcp/JsonRpc.hpp"

namespace od::core::mcp {

// Protocol versions this client speaks, newest first (spec 8.1.2).
inline constexpr const char* kProtocolVersions[] = {"2025-06-18", "2025-03-26"};

// One MCP server as configured (spec 8.3). Secret values are resolved by the owner before connecting.
struct McpServerConfig {
  std::string name;
  std::string transport = "stdio";  // stdio | http | sse
  std::string command;
  std::vector<std::string> args{};
  std::map<std::string, std::string> env{};
  std::string url{};
  std::map<std::string, std::string> headers{};  // http/sse, e.g. Authorization (resolved secret)
  std::string workspace{};                       // stdio: working directory inside the sandbox
  bool writableWorkspace = false;
  bool trusted = false;  // untrusted servers ask on every call
  bool enabled = true;
  bool network = false;  // stdio: network inside the sandbox
  std::chrono::milliseconds initializeTimeout{30000};
  std::chrono::milliseconds callTimeout{120000};
  std::chrono::milliseconds requestTimeout{30000};
  int maxCallsPerMinute = 60;
  std::size_t maxResponseBytes = 10U * 1024U * 1024U;
};

// A byte pipe for JSON-RPC frames. All handlers run on the connection's thread.
class IMcpTransport {
 public:
  struct Handlers {
    std::function<void()> opened;
    std::function<void(nlohmann::json)> message;  // one frame: an object or a batch array
    std::function<void(std::string)> closed;      // unexpected end; never after close()
    std::function<void(std::string)> log;         // stderr lines, transport diagnostics
  };
  virtual ~IMcpTransport() = default;
  virtual void open(Handlers handlers) = 0;
  virtual void send(const nlohmann::json& message) = 0;
  virtual void close() = 0;
  virtual void setProtocolVersion(const std::string& /*version*/) {}
  [[nodiscard]] virtual std::string describe() const = 0;  // the exact command or URL (shown before adding)
};
using TransportFactory = std::function<std::unique_ptr<IMcpTransport>()>;

struct McpError {
  int code = 0;  // 0 = no error
  std::string message;
  explicit operator bool() const { return code != 0; }
};

struct McpTool {
  std::string name;
  std::string title;
  std::string description;
  nlohmann::json inputSchema = nlohmann::json::object();
  nlohmann::json annotations = nlohmann::json::object();
  [[nodiscard]] std::string fingerprint() const;  // SHA-256 over what the model and the user see
};
struct McpResource {
  std::string uri;
  std::string name;
  std::string description;
  std::string mimeType;
};
struct McpPrompt {
  std::string name;
  std::string description;
  nlohmann::json arguments = nlohmann::json::array();
};

// One JSON-RPC message seen on the wire, for the activity timeline and the MCP log (spec 8.3).
struct McpTraffic {
  bool outgoing = false;
  std::string kind;  // request | response | notification | error
  std::string method;
  nlohmann::json message;
  std::optional<std::int64_t> latencyMs;
};

// Lifecycle, requests and catalog of one server (spec 8.1). Lives on the GUI thread.
class McpConnection final : public QObject {
  Q_OBJECT

 public:
  enum class State : std::uint8_t { Disconnected, Connecting, Connected, Error };
  struct Options {
    std::chrono::milliseconds reconnectBase{1000};
    std::chrono::milliseconds reconnectMax{60000};
    int maxRestarts = 5;  // circuit breaker: more unexpected ends than this in `restartWindow` stop reconnecting
    std::chrono::milliseconds restartWindow{std::chrono::minutes(5)};
  };
  using Callback = std::function<void(const nlohmann::json& result, const McpError& error)>;

  McpConnection(McpServerConfig config, TransportFactory factory, Options options, QObject* parent = nullptr);
  ~McpConnection() override;

  void connectToServer();
  void disconnectFromServer();

  [[nodiscard]] const McpServerConfig& config() const noexcept { return config_; }
  [[nodiscard]] State state() const noexcept { return state_; }
  [[nodiscard]] const std::string& lastError() const noexcept { return lastError_; }
  [[nodiscard]] const std::string& protocolVersion() const noexcept { return protocolVersion_; }
  [[nodiscard]] const std::string& serverName() const noexcept { return serverName_; }
  [[nodiscard]] const nlohmann::json& serverCapabilities() const noexcept { return capabilities_; }
  [[nodiscard]] const std::vector<McpTool>& tools() const noexcept { return tools_; }
  [[nodiscard]] const std::vector<McpResource>& resources() const noexcept { return resources_; }
  [[nodiscard]] const std::vector<McpResource>& resourceTemplates() const noexcept { return templates_; }
  [[nodiscard]] const std::vector<McpPrompt>& prompts() const noexcept { return prompts_; }
  [[nodiscard]] std::string describe() const;
  [[nodiscard]] int restarts() const noexcept { return static_cast<int>(restartTimes_.size()); }

  // Sends a request; `done` runs exactly once (result or error), also on timeout (which sends
  // notifications/cancelled) and on disconnect. Returns the request id.
  std::int64_t request(const std::string& method, nlohmann::json params, Callback done,
                       std::optional<std::chrono::milliseconds> timeout = std::nullopt);
  void cancel(std::int64_t id, const std::string& reason);
  void notify(const std::string& method, nlohmann::json params);
  // tools/call with the per-server rate limit and call timeout.
  std::int64_t callTool(const std::string& name, nlohmann::json arguments, Callback done);
  void setRoots(std::vector<std::string> folders);  // answered to roots/list

  void setTrafficSink(std::function<void(const McpTraffic&)> sink) { trafficSink_ = std::move(sink); }
  void setLogSink(std::function<void(const std::string&)> sink) { logSink_ = std::move(sink); }

 signals:
  void stateChanged();
  void catalogChanged();

 private:
  struct Pending {
    std::string method;
    Callback done;
    std::unique_ptr<QTimer> timer;
    std::int64_t sentUs = 0;
  };
  void setState(State s, std::string error = {});
  void onOpened();
  void onFrame(const nlohmann::json& frame);
  void onMessage(const RpcMessage& m);
  void onClosed(const std::string& error);
  void onServerRequest(const RpcMessage& m);
  void initialized(const nlohmann::json& result);
  void refreshTools();
  void refreshResources();
  void refreshPrompts();
  void listAll(const std::string& method, const std::string& key, std::function<void(nlohmann::json)> done,
               nlohmann::json acc = nlohmann::json::array(), std::string cursor = {});
  void send(const nlohmann::json& message, const std::string& kind, const std::string& method,
            std::optional<std::int64_t> latencyMs = std::nullopt);
  void failAll(int code, const std::string& message);
  void scheduleReconnect();
  void log(const std::string& line);
  [[nodiscard]] static std::int64_t nowUs();

  McpServerConfig config_;
  TransportFactory factory_;
  Options options_;
  std::unique_ptr<IMcpTransport> transport_;
  State state_ = State::Disconnected;
  std::string lastError_;
  std::string protocolVersion_;
  std::string serverName_;
  nlohmann::json capabilities_ = nlohmann::json::object();
  std::vector<McpTool> tools_;
  std::vector<McpResource> resources_;
  std::vector<McpResource> templates_;
  std::vector<McpPrompt> prompts_;
  std::vector<std::string> roots_;
  std::map<std::int64_t, Pending> pending_;
  std::int64_t nextId_ = 0;
  std::deque<std::int64_t> restartTimes_;  // ms, for the circuit breaker
  std::deque<std::int64_t> callTimes_;     // ms, for the rate limit
  int reconnectAttempt_ = 0;
  QTimer reconnectTimer_;
  bool wanted_ = false;           // the user wants it connected
  std::uint64_t generation_ = 0;  // ignores callbacks of a replaced transport
  std::function<void(const McpTraffic&)> trafficSink_;
  std::function<void(const std::string&)> logSink_;
};

[[nodiscard]] std::string_view toString(McpConnection::State s) noexcept;

}  // namespace od::core::mcp
