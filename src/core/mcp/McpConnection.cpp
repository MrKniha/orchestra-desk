#include "od/core/mcp/McpConnection.hpp"

#include <algorithm>
#include <utility>

#include <QCryptographicHash>
#include <QDateTime>

namespace od::core::mcp {
namespace {

using nlohmann::json;

std::int64_t nowMs() { return QDateTime::currentMSecsSinceEpoch(); }

std::string str(const json& o, const char* key) {
  const auto it = o.find(key);
  return it != o.end() && it->is_string() ? it->get<std::string>() : std::string();
}

bool supported(const std::string& version) {
  return std::any_of(std::begin(kProtocolVersions), std::end(kProtocolVersions),
                     [&](const char* v) { return version == v; });
}

}  // namespace

std::string McpTool::fingerprint() const {
  const json seen = {{"name", name},
                     {"title", title},
                     {"description", description},
                     {"inputSchema", inputSchema},
                     {"annotations", annotations}};
  const auto text = seen.dump();
  return QCryptographicHash::hash(QByteArray::fromStdString(text), QCryptographicHash::Sha256)
      .toHex()
      .toStdString();
}

std::string_view toString(McpConnection::State s) noexcept {
  switch (s) {
    case McpConnection::State::Disconnected:
      return "disconnected";
    case McpConnection::State::Connecting:
      return "connecting";
    case McpConnection::State::Connected:
      return "connected";
    case McpConnection::State::Error:
      return "error";
  }
  return "unknown";
}

McpConnection::McpConnection(McpServerConfig config, TransportFactory factory, Options options, QObject* parent)
    : QObject(parent), config_(std::move(config)), factory_(std::move(factory)), options_(options) {
  reconnectTimer_.setSingleShot(true);
  connect(&reconnectTimer_, &QTimer::timeout, this, [this] {
    if (wanted_) {
      connectToServer();
    }
  });
}

McpConnection::~McpConnection() {
  wanted_ = false;
  ++generation_;
  if (transport_) {
    transport_->close();
  }
  failAll(rpc::kDisconnected, "connection destroyed");
}

std::int64_t McpConnection::nowUs() { return QDateTime::currentMSecsSinceEpoch() * 1000; }

std::string McpConnection::describe() const {
  if (transport_) {
    return transport_->describe();
  }
  if (config_.transport == "stdio") {
    std::string s = config_.command;
    for (const auto& a : config_.args) {
      s += ' ';
      s += a;
    }
    return s;
  }
  return config_.url;
}

void McpConnection::log(const std::string& line) {
  if (logSink_) {
    logSink_(line);
  }
}

void McpConnection::setState(State s, std::string error) {
  if (!error.empty()) {
    lastError_ = std::move(error);
  } else if (s == State::Connected) {
    lastError_.clear();
  }
  if (s == state_) {
    return;
  }
  state_ = s;
  emit stateChanged();
}

void McpConnection::connectToServer() {
  wanted_ = true;
  reconnectTimer_.stop();
  const auto gen = ++generation_;
  if (transport_) {
    transport_->close();
  }
  failAll(rpc::kDisconnected, "reconnecting");
  transport_ = factory_();
  if (!transport_) {
    setState(State::Error, "no transport for " + config_.transport);
    return;
  }
  setState(State::Connecting);
  IMcpTransport::Handlers h;
  h.opened = [this, gen] {
    if (gen == generation_) {
      onOpened();
    }
  };
  h.message = [this, gen](json frame) {
    if (gen == generation_) {
      onFrame(frame);
    }
  };
  h.closed = [this, gen](std::string why) {
    if (gen == generation_) {
      onClosed(why);
    }
  };
  h.log = [this, gen](std::string line) {
    if (gen == generation_) {
      log(line);
    }
  };
  transport_->open(std::move(h));
}

void McpConnection::disconnectFromServer() {
  wanted_ = false;
  reconnectTimer_.stop();
  ++generation_;
  if (transport_) {
    // Spec 8.1.2: stdio shutdown closes stdin, then terminates; the transport does both.
    transport_->close();
  }
  failAll(rpc::kDisconnected, "disconnected");
  const bool hadCatalog = !tools_.empty() || !resources_.empty() || !prompts_.empty();
  tools_.clear();
  resources_.clear();
  templates_.clear();
  prompts_.clear();
  setState(State::Disconnected);
  if (hadCatalog) {
    emit catalogChanged();
  }
}

void McpConnection::onOpened() {
  const json params = {
      {"protocolVersion", kProtocolVersions[0]},
      {"capabilities", {{"roots", {{"listChanged", true}}}}},
      {"clientInfo", {{"name", "orchestra-desk"}, {"version", "0.1.0"}}}};
  request(
      "initialize", params,
      [this](const json& result, const McpError& error) {
        if (error.code == rpc::kDisconnected) {
          return;  // the connection already ended and handled it
        }
        if (error) {
          lastError_ = "initialize failed: " + error.message;
          if (transport_) {
            transport_->close();
          }
          onClosed(lastError_);
          return;
        }
        initialized(result);
      },
      config_.initializeTimeout);
}

void McpConnection::initialized(const json& result) {
  if (!result.is_object()) {
    onClosed("initialize returned no object");
    return;
  }
  const auto version = str(result, "protocolVersion");
  if (!supported(version)) {
    // Spec 8.1.2: a version we do not speak ends the connection with a clear message.
    ++generation_;
    if (transport_) {
      transport_->close();
    }
    failAll(rpc::kDisconnected, "unsupported protocol version");
    wanted_ = false;
    setState(State::Error, "server speaks MCP " + (version.empty() ? std::string("(none)") : version) +
                               ", this client supports " + kProtocolVersions[0] + " and " + kProtocolVersions[1]);
    return;
  }
  protocolVersion_ = version;
  transport_->setProtocolVersion(version);
  capabilities_ = result.value("capabilities", json::object());
  if (!capabilities_.is_object()) {
    capabilities_ = json::object();
  }
  const auto info = result.value("serverInfo", json::object());
  serverName_ = info.is_object() ? str(info, "name") : std::string();
  notify("notifications/initialized", json::object());
  reconnectAttempt_ = 0;
  setState(State::Connected);
  refreshTools();
  refreshResources();
  refreshPrompts();
}

void McpConnection::listAll(const std::string& method, const std::string& key, std::function<void(json)> done,
                            json acc, std::string cursor) {
  json params = json::object();
  if (!cursor.empty()) {
    params["cursor"] = cursor;
  }
  const auto gen = generation_;
  request(method, params,
          [this, method, key, done = std::move(done), acc = std::move(acc), gen](const json& result,
                                                                                const McpError& error) mutable {
            if (gen != generation_) {
              return;
            }
            if (error) {
              log(method + " failed: " + error.message);
              done(std::move(acc));
              return;
            }
            if (const auto it = result.find(key); it != result.end() && it->is_array()) {
              for (const auto& item : *it) {
                acc.push_back(item);
              }
            }
            const auto next = str(result, "nextCursor");
            // A guard against servers that page forever.
            if (!next.empty() && acc.size() < 10000) {
              listAll(method, key, std::move(done), std::move(acc), next);
            } else {
              done(std::move(acc));
            }
          });
}

void McpConnection::refreshTools() {
  if (!capabilities_.contains("tools")) {
    return;
  }
  listAll("tools/list", "tools", [this](json items) {
    std::vector<McpTool> tools;
    for (const auto& t : items) {
      if (!t.is_object() || str(t, "name").empty()) {
        continue;
      }
      McpTool tool;
      tool.name = str(t, "name");
      tool.title = str(t, "title");
      tool.description = str(t, "description");
      tool.inputSchema = t.value("inputSchema", json::object());
      if (!tool.inputSchema.is_object()) {
        tool.inputSchema = json::object();
      }
      tool.annotations = t.value("annotations", json::object());
      if (!tool.annotations.is_object()) {
        tool.annotations = json::object();
      }
      tools.push_back(std::move(tool));
    }
    tools_ = std::move(tools);
    emit catalogChanged();
  });
}

void McpConnection::refreshResources() {
  if (!capabilities_.contains("resources")) {
    return;
  }
  const auto parse = [](const json& items, const char* uriKey) {
    std::vector<McpResource> out;
    for (const auto& r : items) {
      if (!r.is_object()) {
        continue;
      }
      out.push_back({str(r, uriKey), str(r, "name"), str(r, "description"), str(r, "mimeType")});
    }
    return out;
  };
  listAll("resources/list", "resources", [this, parse](json items) {
    resources_ = parse(items, "uri");
    emit catalogChanged();
  });
  listAll("resources/templates/list", "resourceTemplates", [this, parse](json items) {
    templates_ = parse(items, "uriTemplate");
    emit catalogChanged();
  });
}

void McpConnection::refreshPrompts() {
  if (!capabilities_.contains("prompts")) {
    return;
  }
  listAll("prompts/list", "prompts", [this](json items) {
    std::vector<McpPrompt> prompts;
    for (const auto& p : items) {
      if (!p.is_object()) {
        continue;
      }
      auto args = p.value("arguments", json::array());
      prompts.push_back({str(p, "name"), str(p, "description"), args.is_array() ? args : json::array()});
    }
    prompts_ = std::move(prompts);
    emit catalogChanged();
  });
}

void McpConnection::send(const json& message, const std::string& kind, const std::string& method,
                         std::optional<std::int64_t> latencyMs) {
  if (trafficSink_) {
    trafficSink_({true, kind, method, message, latencyMs});
  }
  if (transport_) {
    transport_->send(message);
  }
}

std::int64_t McpConnection::request(const std::string& method, json params, Callback done,
                                    std::optional<std::chrono::milliseconds> timeout) {
  const auto id = ++nextId_;
  if (!transport_ || (state_ != State::Connected && method != "initialize")) {
    done(json(), {rpc::kDisconnected, "server " + config_.name + " is not connected"});
    return id;
  }
  Pending p;
  p.method = method;
  p.done = std::move(done);
  p.sentUs = nowUs();
  p.timer = std::make_unique<QTimer>();
  p.timer->setSingleShot(true);
  const auto t = timeout.value_or(config_.requestTimeout);
  connect(p.timer.get(), &QTimer::timeout, this, [this, id, t] {
    auto it = pending_.find(id);
    if (it == pending_.end()) {
      return;
    }
    auto entry = std::move(it->second);
    pending_.erase(it);
    entry.timer.release()->deleteLater();  // we are inside its timeout signal
    const auto why = "timed out after " + std::to_string(t.count()) + " ms";
    notify("notifications/cancelled", {{"requestId", id}, {"reason", why}});
    entry.done(json(), {rpc::kTimeout, entry.method + " " + why});
  });
  p.timer->start(t);
  pending_.emplace(id, std::move(p));
  send(makeRequest(id, method, std::move(params)), "request", method);
  return id;
}

void McpConnection::cancel(std::int64_t id, const std::string& reason) {
  auto it = pending_.find(id);
  if (it == pending_.end()) {
    return;
  }
  auto entry = std::move(it->second);
  pending_.erase(it);
  notify("notifications/cancelled", {{"requestId", id}, {"reason", reason}});
  entry.done(json(), {rpc::kCancelled, reason});
}

void McpConnection::notify(const std::string& method, json params) {
  if (!transport_) {
    return;
  }
  send(makeNotification(method, std::move(params)), "notification", method);
}

std::int64_t McpConnection::callTool(const std::string& name, json arguments, Callback done) {
  const auto now = nowMs();
  while (!callTimes_.empty() && now - callTimes_.front() >= 60000) {
    callTimes_.pop_front();
  }
  if (config_.maxCallsPerMinute > 0 && std::cmp_greater_equal(callTimes_.size(), config_.maxCallsPerMinute)) {
    done(json(), {rpc::kRateLimited, "rate limit: more than " + std::to_string(config_.maxCallsPerMinute) +
                                         " calls per minute to " + config_.name});
    return 0;
  }
  callTimes_.push_back(now);
  return request("tools/call", {{"name", name}, {"arguments", std::move(arguments)}}, std::move(done),
                 config_.callTimeout);
}

void McpConnection::setRoots(std::vector<std::string> folders) {
  if (folders == roots_) {
    return;
  }
  roots_ = std::move(folders);
  if (state_ == State::Connected) {
    notify("notifications/roots/list_changed", json::object());
  }
}

void McpConnection::onFrame(const json& frame) {
  for (const auto& m : parseValue(frame)) {
    onMessage(m);
  }
}

void McpConnection::onMessage(const RpcMessage& m) {
  switch (m.kind) {
    case RpcMessage::Kind::Result:
    case RpcMessage::Kind::Error: {
      if (!m.id.is_number_integer()) {
        log("response with an unknown id");
        return;
      }
      const auto it = pending_.find(m.id.get<std::int64_t>());
      if (it == pending_.end()) {
        return;  // late answer after a timeout or cancel
      }
      auto entry = std::move(it->second);
      pending_.erase(it);
      const auto latency = (nowUs() - entry.sentUs) / 1000;
      const bool ok = m.kind == RpcMessage::Kind::Result;
      if (trafficSink_) {
        json raw = ok ? makeResult(m.id, m.result) : makeError(m.id, m.errorCode, m.errorMessage);
        trafficSink_({false, ok ? "response" : "error", entry.method, std::move(raw), latency});
      }
      if (ok) {
        entry.done(m.result, {});
      } else {
        entry.done(json(), {m.errorCode == 0 ? rpc::kInternalError : m.errorCode, m.errorMessage});
      }
      return;
    }
    case RpcMessage::Kind::Notification: {
      if (trafficSink_) {
        trafficSink_({false, "notification", m.method, makeNotification(m.method, m.params), std::nullopt});
      }
      if (m.method == "notifications/tools/list_changed") {
        refreshTools();
      } else if (m.method == "notifications/resources/list_changed") {
        refreshResources();
      } else if (m.method == "notifications/prompts/list_changed") {
        refreshPrompts();
      } else if (m.method == "notifications/message") {
        log(str(m.params, "level") + ": " + m.params.value("data", json()).dump());
      }
      return;
    }
    case RpcMessage::Kind::Request:
      onServerRequest(m);
      return;
    case RpcMessage::Kind::Invalid:
      log("invalid message: " + m.errorMessage);
      if (!m.id.is_null()) {
        send(makeError(m.id, rpc::kInvalidRequest, m.errorMessage), "error", "");
      }
      return;
  }
}

void McpConnection::onServerRequest(const RpcMessage& m) {
  if (trafficSink_) {
    trafficSink_({false, "request", m.method, makeRequest(m.id, m.method, m.params), std::nullopt});
  }
  if (m.method == "ping") {
    send(makeResult(m.id, json::object()), "response", m.method);
    return;
  }
  if (m.method == "roots/list") {
    json roots = json::array();
    for (const auto& r : roots_) {
      std::string uri = r;
      std::replace(uri.begin(), uri.end(), '\\', '/');
      roots.push_back({{"uri", (uri.starts_with('/') ? "file://" : "file:///") + uri}, {"name", uri}});
    }
    send(makeResult(m.id, {{"roots", roots}}), "response", m.method);
    return;
  }
  // sampling/createMessage and elicitation/create are not offered (spec 8.1.4: disabled by default).
  send(makeError(m.id, rpc::kMethodNotFound, "method not supported: " + m.method), "error", m.method);
}

void McpConnection::failAll(int code, const std::string& message) {
  auto pending = std::move(pending_);
  pending_.clear();
  for (auto& [id, entry] : pending) {
    entry.timer.reset();
    entry.done(json(), {code, entry.method + ": " + message});
  }
}

void McpConnection::onClosed(const std::string& error) {
  ++generation_;
  if (transport_) {
    transport_->close();
  }
  failAll(rpc::kDisconnected, error.empty() ? "connection closed" : error);
  const bool hadCatalog = !tools_.empty();
  tools_.clear();
  setState(State::Error, error.empty() ? "connection closed" : error);
  if (hadCatalog) {
    emit catalogChanged();
  }
  log("connection ended: " + lastError_);
  scheduleReconnect();
}

void McpConnection::scheduleReconnect() {
  if (!wanted_) {
    return;
  }
  const auto now = nowMs();
  restartTimes_.push_back(now);
  while (!restartTimes_.empty() && now - restartTimes_.front() > options_.restartWindow.count()) {
    restartTimes_.pop_front();
  }
  if (std::cmp_greater(restartTimes_.size(), options_.maxRestarts)) {
    // Circuit breaker (spec 8.1.5): stop until the user reconnects.
    wanted_ = false;
    setState(State::Error, lastError_ + " (stopped after " + std::to_string(restartTimes_.size()) +
                               " failures; reconnect manually)");
    return;
  }
  const auto shift = std::min(reconnectAttempt_, 16);
  ++reconnectAttempt_;
  const auto delay = std::min(options_.reconnectBase.count() << shift, options_.reconnectMax.count());
  reconnectTimer_.start(std::chrono::milliseconds(delay));
}

}  // namespace od::core::mcp
