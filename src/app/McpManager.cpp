#include "McpManager.hpp"

#include <fstream>
#include <regex>
#include <set>

#include <QDateTime>
#include <QPointer>
#include <QThreadPool>

#include "od/core/util/AtomicFile.hpp"
#include "od/core/util/Inbox.hpp"

namespace od::app {
namespace {

using core::mcp::McpConnection;
using core::mcp::McpServerConfig;
using nlohmann::json;

constexpr std::size_t kMaxLog = 2000;
const std::regex kSecretRef(R"(\$\{secret:([A-Za-z0-9_.\-/]+)\})");

std::map<std::string, std::string> stringMap(const json& j) {
  std::map<std::string, std::string> out;
  if (j.is_object()) {
    for (const auto& [k, v] : j.items()) {
      if (v.is_string()) {
        out[k] = v.get<std::string>();
      }
    }
  }
  return out;
}

}  // namespace

struct McpManager::Server {
  McpServerConfig config;
  std::unique_ptr<McpConnection> connection;
  std::deque<McpLogEntry> log;
  std::vector<std::string> changed;
  std::uint64_t startSerial = 0;
};

McpManager::McpManager(Deps deps, QObject* parent) : QObject(parent), deps_(std::move(deps)) {
  // Read once at startup, before the event loop shows anything (small file).
  std::ifstream in(deps_.stateDir / "approved.json", std::ios::binary);
  if (in) {
    try {
      const auto j = json::parse(in);
      for (const auto& [server, tools] : j.items()) {
        approved_[server] = stringMap(tools);
      }
    } catch (const json::exception&) {
      approved_.clear();  // unreadable: every tool asks once more
    }
  }
}

McpManager::~McpManager() {
  disconnectAll();
}

std::optional<McpServerConfig> McpManager::parseServer(const json& j, const json& defaults, std::string& error) {
  if (!j.is_object()) {
    error = "server entry is not an object";
    return std::nullopt;
  }
  try {
    McpServerConfig c;
    c.name = j.value("name", std::string());
    static const std::regex kName("^[A-Za-z0-9_-]{1,32}$");
    if (!std::regex_match(c.name, kName)) {
      error = "server name must be 1-32 letters, digits, '_' or '-': '" + c.name + "'";
      return std::nullopt;
    }
    c.transport = j.value("transport", std::string("stdio"));
    c.command = j.value("command", std::string());
    if (const auto a = j.find("args"); a != j.end() && a->is_array()) {
      for (const auto& x : *a) {
        if (x.is_string()) {
          c.args.push_back(x.get<std::string>());
        }
      }
    }
    c.env = stringMap(j.value("env", json::object()));
    c.url = j.value("url", std::string());
    c.headers = stringMap(j.value("headers", json::object()));
    c.trusted = j.value("trusted", false);
    c.enabled = j.value("enabled", true);
    c.network = j.value("network", false);
    c.writableWorkspace = j.value("writableWorkspace", false);
    c.maxCallsPerMinute = j.value("maxCallsPerMinute", 60);
    if (defaults.is_object()) {
      c.initializeTimeout = std::chrono::seconds(defaults.value("initializeTimeoutSec", 30));
      c.callTimeout = std::chrono::seconds(defaults.value("toolCallTimeoutSec", 120));
      c.maxResponseBytes = defaults.value("maxResponseBytes", std::size_t{10U * 1024U * 1024U});
    }
    if (c.transport == "stdio" && c.command.empty()) {
      error = c.name + ": stdio server needs a command";
      return std::nullopt;
    }
    if ((c.transport == "http" || c.transport == "sse") && c.url.empty()) {
      error = c.name + ": " + c.transport + " server needs a url";
      return std::nullopt;
    }
    if (c.transport != "stdio" && c.transport != "http" && c.transport != "sse") {
      error = c.name + ": unknown transport " + c.transport;
      return std::nullopt;
    }
    return c;
  } catch (const json::exception& e) {  // a field of the wrong type (found by od_fuzz_mcp_config)
    error = std::string("invalid server entry: ") + e.what();
    return std::nullopt;
  }
}

json McpManager::importClaudeDesktop(const json& doc, std::vector<std::string>& problems) {
  json out = json::array();
  const auto servers = doc.is_object() ? doc.value("mcpServers", json::object()) : json::object();
  if (!servers.is_object()) {
    problems.emplace_back("mcpServers is not an object");
    return out;
  }
  for (const auto& [rawName, s] : servers.items()) {
    std::string name;
    for (const char ch : rawName) {
      const bool ok =
          (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-';
      name += ok ? ch : '-';
    }
    name = name.substr(0, 32);
    if (!s.is_object() || name.empty()) {
      problems.push_back(rawName + ": skipped (not an object)");
      continue;
    }
    try {
      json e = {{"name", name}, {"trusted", false}, {"enabled", true}};
      if (s.contains("command")) {
        e["transport"] = "stdio";
        e["command"] = s.value("command", std::string());
        e["args"] = s.value("args", json::array());
        e["env"] = s.value("env", json::object());
      } else if (s.contains("url")) {
        const auto type = s.value("type", std::string());
        e["transport"] = type == "sse" ? "sse" : "http";
        e["url"] = s.value("url", std::string());
        if (s.contains("headers")) {
          e["headers"] = s["headers"];
        }
      } else {
        problems.push_back(rawName + ": skipped (no command or url)");
        continue;
      }
      if (e.value("env", json::object()).size() > 0 || e.value("headers", json::object()).size() > 0) {
        problems.push_back(rawName + ": move secret values to the keychain and use ${secret:NAME}");
      }
      out.push_back(std::move(e));
    } catch (const json::exception&) {  // a field of the wrong type (found by od_fuzz_mcp_config)
      problems.push_back(rawName + ": skipped (invalid fields)");
    }
  }
  return out;
}

void McpManager::configure(const json& mcpConfig, bool connect) {
  disconnectAll();
  servers_.clear();
  const auto list = mcpConfig.value("servers", json::array());
  for (const auto& j : list) {
    std::string error;
    auto c = parseServer(j, mcpConfig, error);
    if (!c) {
      continue;
    }
    if (c->workspace.empty()) {
      c->workspace = workspace_;
    }
    auto s = std::make_unique<Server>();
    s->config = *c;
    auto& ref = *s;
    servers_[c->name] = std::move(s);
    if (connect && ref.config.enabled) {
      start(ref);
    }
  }
  emit serversChanged();
}

void McpManager::resolveSecrets(McpServerConfig config, std::function<void(McpServerConfig, std::string)> done) {
  // Collect ${secret:NAME} references in env and headers, read each from the keychain, then substitute.
  std::vector<std::string> keys;
  const auto scan = [&](const std::map<std::string, std::string>& m) {
    for (const auto& [k, v] : m) {
      for (std::sregex_iterator it(v.begin(), v.end(), kSecretRef), end; it != end; ++it) {
        keys.push_back((*it)[1].str());
      }
    }
  };
  scan(config.env);
  scan(config.headers);
  if (keys.empty() || deps_.secrets == nullptr) {
    done(std::move(config), {});
    return;
  }
  struct Acc {
    std::map<std::string, std::string> values;
    std::size_t left = 0;
    std::string error;
  };
  auto acc = std::make_shared<Acc>();
  acc->left = keys.size();
  auto finish = [acc, config, done](void) mutable {
    if (!acc->error.empty()) {
      done(std::move(config), acc->error);
      return;
    }
    const auto subst = [&](std::map<std::string, std::string>& m) {
      for (auto& [k, v] : m) {
        std::string out;
        std::sregex_iterator it(v.begin(), v.end(), kSecretRef), end;
        std::size_t last = 0;
        for (; it != end; ++it) {
          out += v.substr(last, static_cast<std::size_t>(it->position()) - last);
          out += acc->values[(*it)[1].str()];
          last = static_cast<std::size_t>(it->position() + it->length());
        }
        v = out + v.substr(last);
      }
    };
    subst(config.env);
    subst(config.headers);
    done(std::move(config), {});
  };
  auto shared = std::make_shared<decltype(finish)>(std::move(finish));
  for (const auto& key : keys) {
    deps_.secrets->read(key, [acc, key, shared](std::optional<std::string> value, std::string error) {
      if (!value) {
        acc->error = "secret " + key + " not found" + (error.empty() ? "" : ": " + error);
      } else {
        acc->values[key] = *value;
      }
      if (--acc->left == 0) {
        (*shared)();
      }
    });
  }
}

void McpManager::start(Server& s) {
  const auto serial = ++s.startSerial;
  QPointer<McpManager> self(this);
  const std::string name = s.config.name;
  resolveSecrets(s.config, [self, name, serial](McpServerConfig resolved, std::string error) {
    if (!self) {
      return;
    }
    const auto it = self->servers_.find(name);
    if (it == self->servers_.end() || it->second->startSerial != serial) {
      return;
    }
    auto& srv = *it->second;
    if (!error.empty()) {
      self->appendLog(srv, {QDateTime::currentMSecsSinceEpoch(), false, "error", "", error, std::nullopt});
      emit self->serversChanged();
      return;
    }
    srv.connection.reset();
    auto factory = self->deps_.factoryFor ? self->deps_.factoryFor(resolved) : core::mcp::TransportFactory();
    srv.connection = std::make_unique<McpConnection>(resolved, std::move(factory), self->deps_.connectionOptions);
    auto* conn = srv.connection.get();
    conn->setRoots(self->roots_);
    conn->setTrafficSink([self, name](const core::mcp::McpTraffic& t) {
      if (self && self->servers_.count(name) != 0) {
        self->onTraffic(*self->servers_.at(name), t);
      }
    });
    conn->setLogSink([self, name](const std::string& line) {
      if (self && self->servers_.count(name) != 0) {
        self->appendLog(*self->servers_.at(name),
                        {QDateTime::currentMSecsSinceEpoch(), false, "stderr", "", line, std::nullopt});
      }
    });
    connect(conn, &McpConnection::stateChanged, self, [self, name] {
      if (self && self->servers_.count(name) != 0) {
        self->onCatalog(*self->servers_.at(name));
        emit self->serversChanged();
      }
    });
    connect(conn, &McpConnection::catalogChanged, self, [self, name] {
      if (self && self->servers_.count(name) != 0) {
        self->onCatalog(*self->servers_.at(name));
        emit self->serversChanged();
      }
    });
    conn->connectToServer();
  });
}

void McpManager::onCatalog(Server& s) {
  const auto& name = s.config.name;
  const bool connected = s.connection && s.connection->state() == McpConnection::State::Connected;
  std::set<std::string> present;
  s.changed.clear();
  bool approvalsChanged = false;
  if (connected) {
    auto& approved = approved_[name];
    for (const auto& tool : s.connection->tools()) {
      present.insert(tool.name);
      const auto key = name + "/" + tool.name;
      auto& state = toolStates_[key];
      if (!state) {
        state = std::make_shared<core::mcp::McpToolState>();
        deps_.tools->add(
            std::make_unique<core::mcp::McpToolAdapter>(name, tool.name, state, core::util::Inbox::of(this)));
      }
      const auto fp = tool.fingerprint();
      // First sight: the user added this server and saw its command, so its tools start approved.
      if (approved.count(tool.name) == 0) {
        approved[tool.name] = fp;
        approvalsChanged = true;
      }
      if (approved[tool.name] != fp) {
        s.changed.push_back(tool.name);
      }
      const std::lock_guard lock(state->mutex);
      state->tool = tool;
      state->present = true;
      state->trusted = s.config.trusted;
      state->maxResponseBytes = s.config.maxResponseBytes;
      state->approvedFingerprint = approved[tool.name];
      state->connection = s.connection.get();
    }
  }
  const auto prefix = name + "/";
  for (auto& [key, state] : toolStates_) {
    if (key.rfind(prefix, 0) == 0 && present.count(key.substr(prefix.size())) == 0) {
      const std::lock_guard lock(state->mutex);
      state->present = false;
    }
  }
  if (approvalsChanged) {
    saveApprovals();
  }
}

void McpManager::approveChanges(const std::string& server) {
  const auto it = servers_.find(server);
  if (it == servers_.end() || !it->second->connection) {
    return;
  }
  for (const auto& tool : it->second->connection->tools()) {
    approved_[server][tool.name] = tool.fingerprint();
  }
  saveApprovals();
  onCatalog(*it->second);
  emit serversChanged();
}

void McpManager::saveApprovals() const {
  json j = json::object();
  for (const auto& [server, tools] : approved_) {
    j[server] = tools;
  }
  // Pool thread: the GUI thread does no file I/O.
  QThreadPool::globalInstance()->start([dir = deps_.stateDir, text = j.dump(2)] {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    try {
      core::util::writeFileAtomic(dir / "approved.json", text);
    } catch (const std::exception&) {  // the approvals are asked again next time
    }
  });
}

void McpManager::onTraffic(Server& s, const core::mcp::McpTraffic& t) {
  appendLog(s, {QDateTime::currentMSecsSinceEpoch(), t.outgoing, t.kind, t.method,
                t.message.dump(-1, ' ', false, json::error_handler_t::replace), t.latencyMs});
  if (deps_.bus == nullptr) {
    return;
  }
  core::events::ActivityEvent ev;
  ev.projectId = "global";
  ev.type = t.kind == "notification"              ? core::events::EventType::McpNotification
            : (t.kind == "request" && t.outgoing) ? core::events::EventType::McpRequest
            : (t.kind == "request")               ? core::events::EventType::McpNotification
                                                  : core::events::EventType::McpResponse;
  ev.status = t.kind == "error" ? core::events::EventStatus::Error : core::events::EventStatus::Ok;
  ev.summary = s.config.name + (t.outgoing ? " ← " : " → ") + (t.method.empty() ? t.kind : t.method);
  auto text = t.message.dump(-1, ' ', false, json::error_handler_t::replace);
  if (text.size() > 64 * 1024) {
    text = json{{"truncated", true}, {"bytes", text.size()}}.dump();
  }
  (t.outgoing ? ev.inputJson : ev.outputJson) = std::move(text);
  ev.durationMs = t.latencyMs;
  ev.trustLevel = t.outgoing ? core::events::TrustLevel::Trusted : core::events::TrustLevel::Untrusted;
  deps_.bus->publish(std::move(ev));
}

void McpManager::appendLog(Server& s, McpLogEntry e) {
  s.log.push_back(std::move(e));
  while (s.log.size() > kMaxLog) {
    s.log.pop_front();
  }
  emit logAppended(QString::fromStdString(s.config.name));
}

void McpManager::setRoots(std::vector<std::string> roots) {
  roots_ = std::move(roots);
  for (auto& [name, s] : servers_) {
    if (s->connection) {
      s->connection->setRoots(roots_);
    }
  }
}

void McpManager::reconnect(const std::string& server) {
  if (const auto it = servers_.find(server); it != servers_.end()) {
    start(*it->second);
  }
}

void McpManager::disconnect(const std::string& server) {
  if (const auto it = servers_.find(server); it != servers_.end()) {
    ++it->second->startSerial;
    if (it->second->connection) {
      it->second->connection->disconnectFromServer();
    }
  }
}

void McpManager::disconnectAll() {
  for (auto& [name, s] : servers_) {
    ++s->startSerial;
    if (s->connection) {
      s->connection->disconnectFromServer();
    }
  }
}

std::vector<McpManager::ServerView> McpManager::servers() const {
  std::vector<ServerView> out;
  for (const auto& [name, s] : servers_) {
    ServerView v;
    v.config = s->config;
    v.changedTools = s->changed;
    if (s->connection) {
      v.state = s->connection->state();
      v.error = s->connection->lastError();
      v.command = s->connection->describe();
      v.tools = static_cast<int>(s->connection->tools().size());
      v.resources = static_cast<int>(s->connection->resources().size());
      v.prompts = static_cast<int>(s->connection->prompts().size());
    } else {
      v.command = s->config.transport == "stdio" ? s->config.command : s->config.url;
      for (const auto& a : s->config.args) {
        if (s->config.transport == "stdio") {
          v.command += " " + a;
        }
      }
    }
    // Secrets never reach the UI: show the configured (unresolved) form.
    v.config.env = s->config.env;
    v.config.headers = s->config.headers;
    out.push_back(std::move(v));
  }
  return out;
}

McpConnection* McpManager::connection(const std::string& server) const {
  const auto it = servers_.find(server);
  return it == servers_.end() ? nullptr : it->second->connection.get();
}

const std::deque<McpLogEntry>& McpManager::log(const std::string& server) const {
  static const std::deque<McpLogEntry> kEmpty;
  const auto it = servers_.find(server);
  return it == servers_.end() ? kEmpty : it->second->log;
}

int McpManager::connectedCount() const {
  int n = 0;
  for (const auto& [name, s] : servers_) {
    n += s->connection && s->connection->state() == McpConnection::State::Connected ? 1 : 0;
  }
  return n;
}

}  // namespace od::app
