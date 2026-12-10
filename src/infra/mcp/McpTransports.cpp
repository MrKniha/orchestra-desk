#include "od/infra/mcp/McpTransports.hpp"

#include <QProcess>
#include <QProcessEnvironment>
#include <QTimer>

#include "od/core/util/Inbox.hpp"
#include "od/infra/net/StreamParsers.hpp"

namespace od::infra::mcp {
namespace {

using core::mcp::IMcpTransport;
using core::mcp::McpServerConfig;
using nlohmann::json;
namespace fs = std::filesystem;

std::string joinCommand(const McpServerConfig& c) {
  std::string s = c.command;
  for (const auto& a : c.args) {
    s += ' ';
    s += a.find(' ') != std::string::npos ? '"' + a + '"' : a;
  }
  return s;
}

// ---------------------------------------------------------------- stdio

class StdioTransport final : public IMcpTransport {
 public:
  StdioTransport(McpServerConfig config, sandbox::ISandbox& sandbox)
      : config_(std::move(config)), sandbox_(sandbox), parser_(config_.maxResponseBytes) {}
  ~StdioTransport() override { close(); }

  void open(Handlers handlers) override {
    h_ = std::move(handlers);
    // Report asynchronously so the caller's state is consistent when the handler runs.
    QTimer::singleShot(0, &anchor_, [this] { start(); });
  }

  void send(const json& message) override {
    if (process_ && process_->state() == QProcess::Running) {
      auto line = message.dump(-1, ' ', false, json::error_handler_t::replace);
      line += '\n';
      process_->write(line.data(), static_cast<qint64>(line.size()));
    }
  }

  void close() override {
    if (!process_) {
      return;
    }
    closing_ = true;
    QObject::disconnect(process_.get(), nullptr, &anchor_, nullptr);
    // Spec 8.1.2 shutdown: close stdin, wait, then terminate, then kill.
    if (process_->state() != QProcess::NotRunning) {
      process_->closeWriteChannel();
      if (!process_->waitForFinished(300)) {
        confinement_->killTree(false);
        if (!process_->waitForFinished(700)) {
          confinement_->killTree(true);
          process_->kill();
          process_->waitForFinished(1000);
        }
      }
    }
    if (confinement_) {
      confinement_->killTree(true);
    }
    process_.reset();
    confinement_.reset();
  }

  [[nodiscard]] std::string describe() const override { return joinCommand(config_); }

 private:
  // Deferred: the handler may destroy this transport, which must not happen inside a QProcess signal.
  void fail(const std::string& why) {
    if (closing_) {
      return;
    }
    closing_ = true;
    QTimer::singleShot(0, &anchor_, [this, why] {
      if (h_.closed) {
        h_.closed(why);
      }
    });
  }

  void start() {
    if (!sandbox_.available()) {
      fail("sandbox '" + sandbox_.name() + "' is not available");
      return;
    }
    sandbox::SandboxSpec spec;
    const std::string dir = config_.workspace.empty() ? std::string(".") : config_.workspace;
    spec.workspace = fs::path(std::u8string(dir.begin(), dir.end()));
    spec.writableWorkspace = config_.writableWorkspace;
    spec.network = config_.network;
    spec.cpuTime = std::chrono::hours(24);  // a server lives as long as the connection
    const auto exe = sandbox::resolveProgram(config_.command, spec.workspace);
    if (exe.empty()) {
      fail("program not found: " + config_.command);
      return;
    }
    process_ = std::make_unique<QProcess>();
    QProcessEnvironment env;
    for (const auto& [k, v] : sandbox::filteredEnvironment(config_.env)) {
      env.insert(QString::fromStdString(k), QString::fromStdString(v));
    }
    process_->setProcessEnvironment(env);
    process_->setWorkingDirectory(QString::fromStdU16String(spec.workspace.u16string()));
    try {
      confinement_ = sandbox_.prepare(*process_, spec, exe, config_.args);
    } catch (const std::exception& e) {
      fail(std::string("sandbox setup failed: ") + e.what());
      return;
    }
    QObject::connect(process_.get(), &QProcess::readyReadStandardOutput, &anchor_, [this] { readOut(); });
    QObject::connect(process_.get(), &QProcess::readyReadStandardError, &anchor_, [this] { readErr(); });
    QObject::connect(process_.get(), &QProcess::errorOccurred, &anchor_, [this](QProcess::ProcessError e) {
      if (e == QProcess::FailedToStart) {
        fail("failed to start: " + process_->errorString().toStdString());
      }
    });
    QObject::connect(process_.get(), &QProcess::finished, &anchor_, [this](int code, QProcess::ExitStatus st) {
      readOut();
      readErr();
      fail(st == QProcess::CrashExit ? std::string("server crashed")
                                     : "server exited with code " + std::to_string(code));
    });
    process_->start();
    if (!process_->waitForStarted(10000)) {
      fail("failed to start: " + process_->errorString().toStdString());
      return;
    }
    confinement_->started(process_->processId());
    if (h_.opened) {
      h_.opened();
    }
  }

  void readOut() {
    if (!process_) {
      return;
    }
    const auto chunk = process_->readAllStandardOutput();
    parser_.feed(
        std::string_view(chunk.constData(), static_cast<std::size_t>(chunk.size())),
        [this](json&& v) {
          if (!closing_ && h_.message) {
            h_.message(std::move(v));
          }
        },
        [this](const std::string& e) {
          if (h_.log) {
            h_.log("stdout: " + e);
          }
        });
  }

  void readErr() {
    if (!process_) {
      return;
    }
    errLine_ += process_->readAllStandardError().toStdString();
    std::size_t pos = 0;
    while ((pos = errLine_.find('\n')) != std::string::npos) {
      // Windows servers end lines with \r\n; the log gets the line without its terminator.
      const std::size_t end = pos > 0 && errLine_[pos - 1] == '\r' ? pos - 1 : pos;
      if (h_.log) {
        h_.log(errLine_.substr(0, end));
      }
      errLine_.erase(0, pos + 1);
    }
    if (errLine_.size() > 64 * 1024) {
      errLine_.clear();
    }
  }

  McpServerConfig config_;
  sandbox::ISandbox& sandbox_;
  net::NdjsonParser parser_;
  Handlers h_;
  QObject anchor_;
  std::unique_ptr<QProcess> process_;
  std::unique_ptr<sandbox::Confinement> confinement_;
  std::string errLine_;
  bool closing_ = false;
};

// ---------------------------------------------------------------- HTTP common

// Runs HTTP requests on the client thread and delivers results on the owner's (GUI) thread.
class HttpBase : public IMcpTransport {
 public:
  HttpBase(McpServerConfig config, net::IHttpClient& http)
      : config_(std::move(config)), http_(http), alive_(std::make_shared<bool>(true)) {}
  ~HttpBase() override { *alive_ = false; }

  [[nodiscard]] std::string describe() const override { return config_.url; }

 protected:
  struct Reply {
    int status = 0;
    std::map<std::string, std::string> headers;
    std::string body;
    net::HttpError error;
  };
  // Streams: onEvent for each SSE event (if the reply is an event stream), then done with the rest.
  using EventSink = std::function<void(net::SseEvent&&)>;

  void startRequest(net::HttpRequest req, EventSink onEvent, std::function<void(Reply)> done,
                    std::function<void(net::HttpRequestId)> started = {}) {
    auto gui = core::util::Inbox::of(&anchor_);
    auto alive = alive_;
    const auto maxBytes = config_.maxResponseBytes;
    for (const auto& [k, v] : config_.headers) {
      req.headers.emplace_back(QByteArray::fromStdString(k), QByteArray::fromStdString(v));
    }
    req.followRedirects = false;
    auto* http = &http_;
    http_.schedule(std::chrono::milliseconds(0),
                   [http, req = std::move(req), gui, alive, maxBytes, onEvent = std::move(onEvent),
                    done = std::move(done), started = std::move(started)]() mutable {
                     struct State {
                       Reply reply;
                       bool sse = false;
                       net::SseParser parser;
                       explicit State(std::size_t max) : parser(max) {}
                     };
                     auto st = std::make_shared<State>(maxBytes);
                     net::HttpCallbacks cb;
                     cb.onResponse = [st](int status, const std::map<std::string, std::string>& headers) {
                       st->reply.status = status;
                       st->reply.headers = headers;
                       const auto it = headers.find("content-type");
                       st->sse = it != headers.end() && it->second.find("text/event-stream") != std::string::npos;
                     };
                     cb.onData = [st, gui, alive, onEvent, maxBytes](const QByteArray& chunk) {
                       if (st->sse && st->reply.status / 100 == 2) {
                         st->parser.feed(std::string_view(chunk.constData(), static_cast<std::size_t>(chunk.size())),
                                         [&](net::SseEvent&& e) {
                                           gui.post([alive, onEvent, e = std::move(e)]() mutable {
                                             if (*alive && onEvent) {
                                               onEvent(std::move(e));
                                             }
                                           });
                                         });
                       } else if (st->reply.body.size() < maxBytes) {
                         st->reply.body.append(chunk.constData(), static_cast<std::size_t>(chunk.size()));
                       }
                     };
                     cb.onFinished = [st, gui, alive, done](const net::HttpError& error) {
                       st->reply.error = error;
                       gui.post([alive, done, reply = std::move(st->reply)]() mutable {
                         if (*alive && done) {
                           done(std::move(reply));
                         }
                       });
                     };
                     const auto id = http->start(std::move(req), std::move(cb));
                     if (started) {
                       gui.post([alive, started, id] {
                         if (*alive) {
                           started(id);
                         }
                       });
                     }
                   });
  }

  void abortRequest(net::HttpRequestId id) {
    auto* http = &http_;
    http_.schedule(std::chrono::milliseconds(0), [http, id] { http->abort(id); });
  }

  void deliver(const std::string& text) {
    if (closed_ || text.empty()) {
      return;
    }
    try {
      auto v = json::parse(text);
      if (h_.message) {
        h_.message(std::move(v));
      }
    } catch (const json::exception& e) {
      log(std::string("invalid JSON from server: ") + e.what());
    }
  }

  void fail(const std::string& why) {
    if (!closed_) {
      closed_ = true;
      if (h_.closed) {
        h_.closed(why);
      }
    }
  }

  void log(const std::string& line) {
    if (h_.log) {
      h_.log(line);
    }
  }

  // An error answer for a request that never got one, so the caller does not wait for its timeout.
  void failRequest(const json& message, const std::string& why) {
    if (message.is_object() && message.contains("id") && message.contains("method")) {
      deliver(json{{"jsonrpc", "2.0"},
                   {"id", message["id"]},
                   {"error", {{"code", core::mcp::rpc::kDisconnected}, {"message", why}}}}
                  .dump());
    }
  }

  McpServerConfig config_;
  net::IHttpClient& http_;
  std::shared_ptr<bool> alive_;
  QObject anchor_;
  Handlers h_;
  bool closed_ = false;
};

// ---------------------------------------------------------------- Streamable HTTP

class HttpTransport final : public HttpBase {
 public:
  using HttpBase::HttpBase;
  ~HttpTransport() override { close(); }

  void open(Handlers handlers) override {
    h_ = std::move(handlers);
    const QUrl url(QString::fromStdString(config_.url));
    if (!net::isAllowedEndpoint(url)) {
      QTimer::singleShot(0, &anchor_, [this] { fail("URL must be https (http only for localhost): " + config_.url); });
      return;
    }
    QTimer::singleShot(0, &anchor_, [this] {
      if (!closed_ && h_.opened) {
        h_.opened();
      }
    });
  }

  void setProtocolVersion(const std::string& version) override {
    version_ = version;
    openStream();
  }

  void send(const json& message) override {
    if (closed_) {
      return;
    }
    net::HttpRequest req;
    req.method = "POST";
    req.url = QUrl(QString::fromStdString(config_.url));
    req.headers = baseHeaders();
    req.headers.emplace_back("Content-Type", "application/json");
    req.headers.emplace_back("Accept", "application/json, text/event-stream");
    req.body = QByteArray::fromStdString(message.dump(-1, ' ', false, json::error_handler_t::replace));
    // The connection times requests out itself (and sends notifications/cancelled); this is only a backstop.
    req.transferTimeout = config_.callTimeout + std::chrono::seconds(30);
    const bool isInitialize = message.value("method", std::string()) == "initialize";
    startRequest(
        std::move(req), [this](net::SseEvent&& e) { deliver(e.data); },
        [this, message, isInitialize](Reply r) {
          if (closed_) {
            return;
          }
          if (r.error.kind != net::HttpError::Kind::None) {
            failRequest(message, "HTTP request failed: " + r.error.message);
            return;
          }
          if (isInitialize) {
            if (const auto it = r.headers.find("mcp-session-id"); it != r.headers.end()) {
              session_ = it->second;
            }
          }
          if (r.status == 404 && !session_.empty()) {
            fail("the server ended the session (HTTP 404)");
            return;
          }
          if (r.status / 100 != 2) {
            failRequest(message, "HTTP " + std::to_string(r.status));
            return;
          }
          deliver(r.body);  // empty for SSE replies and for 202 Accepted
        });
  }

  void close() override {
    if (closed_ && stream_ == 0 && session_.empty()) {
      return;
    }
    closed_ = true;
    if (stream_ != 0) {
      abortRequest(stream_);
      stream_ = 0;
    }
    if (!session_.empty()) {
      // Spec: a client that no longer needs the session ends it with DELETE (best effort).
      net::HttpRequest req;
      req.method = "DELETE";
      req.url = QUrl(QString::fromStdString(config_.url));
      req.headers = baseHeaders();
      req.transferTimeout = std::chrono::seconds(5);
      session_.clear();
      startRequest(std::move(req), {}, {});
    }
  }

 private:
  std::vector<std::pair<QByteArray, QByteArray>> baseHeaders() const {
    std::vector<std::pair<QByteArray, QByteArray>> h;
    if (!session_.empty()) {
      h.emplace_back("Mcp-Session-Id", QByteArray::fromStdString(session_));
    }
    if (!version_.empty()) {
      h.emplace_back("MCP-Protocol-Version", QByteArray::fromStdString(version_));
    }
    return h;
  }

  // Optional server-to-client stream; 405 means the server has none.
  void openStream() {
    if (closed_ || streamTries_ > 5) {
      return;
    }
    ++streamTries_;
    net::HttpRequest req;
    req.method = "GET";
    req.url = QUrl(QString::fromStdString(config_.url));
    req.headers = baseHeaders();
    req.headers.emplace_back("Accept", "text/event-stream");
    if (!lastEventId_.empty()) {
      req.headers.emplace_back("Last-Event-ID", QByteArray::fromStdString(lastEventId_));
    }
    req.transferTimeout = std::chrono::hours(24);
    startRequest(
        std::move(req),
        [this](net::SseEvent&& e) {
          if (!e.id.empty()) {
            lastEventId_ = e.id;
          }
          deliver(e.data);
        },
        [this](Reply r) {
          stream_ = 0;
          if (closed_ || r.status == 405 || r.status == 404 || r.error.kind == net::HttpError::Kind::Cancelled) {
            return;
          }
          QTimer::singleShot(1000 * streamTries_, &anchor_, [this] { openStream(); });
        },
        [this](net::HttpRequestId id) {
          if (closed_) {
            abortRequest(id);
          } else {
            stream_ = id;
          }
        });
  }

  std::string session_;
  std::string version_;
  std::string lastEventId_;
  net::HttpRequestId stream_ = 0;
  int streamTries_ = 0;
};

// ---------------------------------------------------------------- legacy HTTP+SSE

class SseTransport final : public HttpBase {
 public:
  using HttpBase::HttpBase;
  ~SseTransport() override { close(); }

  void open(Handlers handlers) override {
    h_ = std::move(handlers);
    const QUrl url(QString::fromStdString(config_.url));
    if (!net::isAllowedEndpoint(url)) {
      QTimer::singleShot(0, &anchor_, [this] { fail("URL must be https (http only for localhost): " + config_.url); });
      return;
    }
    net::HttpRequest req;
    req.method = "GET";
    req.url = url;
    req.headers.emplace_back("Accept", "text/event-stream");
    req.transferTimeout = std::chrono::hours(24);
    startRequest(
        std::move(req),
        [this](net::SseEvent&& e) {
          if (e.event == "endpoint") {
            const QUrl base(QString::fromStdString(config_.url));
            const QUrl ep = base.resolved(QUrl(QString::fromStdString(e.data)));
            // The endpoint must stay on the same origin.
            if (ep.scheme() != base.scheme() || ep.host() != base.host() || ep.port() != base.port()) {
              fail("server announced an endpoint on another origin");
              return;
            }
            endpoint_ = ep;
            if (h_.opened) {
              h_.opened();
            }
          } else {
            deliver(e.data);
          }
        },
        [this](Reply r) {
          stream_ = 0;
          fail(r.error.kind != net::HttpError::Kind::None
                   ? r.error.message
                   : "event stream ended (HTTP " + std::to_string(r.status) + ")");
        },
        [this](net::HttpRequestId id) {
          if (closed_) {
            abortRequest(id);
          } else {
            stream_ = id;
          }
        });
  }

  void send(const json& message) override {
    if (closed_ || endpoint_.isEmpty()) {
      return;
    }
    net::HttpRequest req;
    req.method = "POST";
    req.url = endpoint_;
    req.headers.emplace_back("Content-Type", "application/json");
    req.body = QByteArray::fromStdString(message.dump(-1, ' ', false, json::error_handler_t::replace));
    req.transferTimeout = config_.callTimeout;
    startRequest(std::move(req), {}, [this, message](Reply r) {
      if (!closed_ && (r.error.kind != net::HttpError::Kind::None || r.status / 100 != 2)) {
        failRequest(message,
                    "POST failed: " + (r.error.message.empty() ? "HTTP " + std::to_string(r.status) : r.error.message));
      }
    });
  }

  void close() override {
    closed_ = true;
    if (stream_ != 0) {
      abortRequest(stream_);
      stream_ = 0;
    }
  }

 private:
  QUrl endpoint_;
  net::HttpRequestId stream_ = 0;
};

}  // namespace

std::unique_ptr<IMcpTransport> makeStdioTransport(McpServerConfig config, sandbox::ISandbox& sandbox) {
  return std::make_unique<StdioTransport>(std::move(config), sandbox);
}

std::unique_ptr<IMcpTransport> makeHttpTransport(McpServerConfig config, net::IHttpClient& http) {
  return std::make_unique<HttpTransport>(std::move(config), http);
}

std::unique_ptr<IMcpTransport> makeSseTransport(McpServerConfig config, net::IHttpClient& http) {
  return std::make_unique<SseTransport>(std::move(config), http);
}

core::mcp::TransportFactory transportFactory(McpServerConfig config, sandbox::ISandbox& sandbox,
                                             net::IHttpClient& http) {
  return [config = std::move(config), &sandbox, &http]() -> std::unique_ptr<IMcpTransport> {
    if (config.transport == "stdio") {
      return makeStdioTransport(config, sandbox);
    }
    if (config.transport == "http") {
      return makeHttpTransport(config, http);
    }
    if (config.transport == "sse") {
      return makeSseTransport(config, http);
    }
    return nullptr;
  };
}

}  // namespace od::infra::mcp
