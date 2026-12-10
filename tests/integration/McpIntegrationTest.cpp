// MCP client integration tests (spec 8, acceptance 16-19) against the mock servers in tests/mock_mcp.
#include <cstdio>
#include <filesystem>
#include <memory>
#include <vector>

#include <QSignalSpy>
#include <QTest>

#include "od/core/events/EventBus.hpp"
#include "od/core/mcp/McpConnection.hpp"
#include "od/core/tools/ToolExecutor.hpp"
#include "od/core/util/Clock.hpp"
#include "od/infra/mcp/McpTransports.hpp"
#include "od/infra/net/HttpClient.hpp"
#include "od/infra/sandbox/Sandbox.hpp"

#include "../mock_mcp/MockMcpHttpServer.hpp"
#include "McpManager.hpp"

namespace fs = std::filesystem;
using namespace od::core::mcp;
using namespace od::core::tools;
using nlohmann::json;

namespace {

class FakePrompter final : public IPermissionPrompter {
 public:
  PromptAnswer answer = PromptAnswer::Deny;
  std::vector<PermissionPrompt> prompts;
  void ask(const PermissionPrompt& p, std::function<void(PromptAnswer)> done) override {
    prompts.push_back(p);
    done(answer);
  }
  void cancelAll() override {}
};

struct Result {
  bool done = false;
  json result;
  McpError error;
};

bool contains(const std::vector<std::string>& v, const std::string& s) {
  return std::find(v.begin(), v.end(), s) != v.end();
}

}  // namespace

class McpIntegrationTest : public QObject {
  Q_OBJECT

  fs::path ws_ = fs::temp_directory_path() / "od_mcp_ws";
  std::unique_ptr<od::infra::sandbox::ISandbox> sandbox_ = od::infra::sandbox::makePlatformSandbox();
  std::unique_ptr<od::infra::net::QtHttpClient> http_;

  McpServerConfig stdioConfig(std::vector<std::string> args = {}) {
    McpServerConfig c;
    c.name = "mock";
    c.transport = "stdio";
    c.command = OD_MOCK_MCP_SERVER;
    c.args = std::move(args);
    c.workspace = ws_.string();
    c.requestTimeout = std::chrono::seconds(10);
    return c;
  }

  McpServerConfig httpConfig(const od::test::MockMcpHttpServer& server) {
    McpServerConfig c;
    c.name = "web";
    c.transport = "http";
    c.url = server.url().toStdString();
    c.headers = {{"Authorization", "Bearer token-1"}};
    c.requestTimeout = std::chrono::seconds(10);
    return c;
  }

  static McpConnection::Options fastReconnect() {
    McpConnection::Options o;
    o.reconnectBase = std::chrono::milliseconds(50);
    return o;
  }

  static Result call(McpConnection& c, const std::string& tool, json args) {
    auto r = std::make_shared<Result>();
    c.callTool(tool, std::move(args), [r](const json& res, const McpError& e) {
      r->done = true;
      r->result = res;
      r->error = e;
    });
    [&] { QVERIFY(QTest::qWaitFor([&] { return r->done; }, 15000)); }();
    return *r;
  }

  static void waitConnected(McpConnection& c) {
    QVERIFY2(QTest::qWaitFor([&] { return c.state() == McpConnection::State::Connected; }, 15000),
             c.lastError().c_str());
    // The catalog arrives right after the handshake.
    QVERIFY(QTest::qWaitFor([&] { return c.tools().size() == 5 && c.prompts().size() == 1; }, 5000));
  }

  bool sandboxUsable() const { return sandbox_->available(); }

 private slots:
  void initTestCase() {
    // ctest reads stdout through a pipe, which the C runtime buffers fully: a crash would lose every line before it.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
  }
  void init() {
    fs::create_directories(ws_);
    http_ = std::make_unique<od::infra::net::QtHttpClient>();
  }
  void cleanup() { http_.reset(); }

  void stdioConnectsDiscoversAndCalls() {
    if (!sandboxUsable()) {
      QSKIP("platform sandbox not available");
    }
    McpConnection c(stdioConfig({"--noise"}),
                    od::infra::mcp::transportFactory(stdioConfig({"--noise"}), *sandbox_, *http_), {});
    std::vector<std::string> logs;
    c.setLogSink([&](const std::string& l) { logs.push_back(l); });
    c.connectToServer();
    waitConnected(c);
    QCOMPARE(c.protocolVersion(), std::string("2025-06-18"));
    QCOMPARE(c.serverName(), std::string("mock-mcp"));
    QCOMPARE(c.resources().size(), std::size_t{1});
    QCOMPARE(c.tools()[0].name, std::string("echo"));  // paginated: 3 pages of 2
    const auto r = call(c, "echo", {{"text", "hi"}});
    QVERIFY(!r.error);
    QCOMPARE(r.result["content"][0]["text"].get<std::string>(), std::string("echo: hi"));
    // stderr reaches the log; a non-JSON stdout line is reported, not fatal.
    QVERIFY(QTest::qWaitFor([&] { return contains(logs, "mock mcp server started"); }, 5000));
    QVERIFY(c.state() == McpConnection::State::Connected);
    c.disconnectFromServer();
    QVERIFY(c.state() == McpConnection::State::Disconnected);
  }

  void stdioCrashReconnectsWithBackoff() {
    if (!sandboxUsable()) {
      QSKIP("platform sandbox not available");
    }
    McpConnection c(stdioConfig(), od::infra::mcp::transportFactory(stdioConfig(), *sandbox_, *http_), fastReconnect());
    c.connectToServer();
    waitConnected(c);
    const auto r = call(c, "crash", json::object());
    QCOMPARE(r.error.code, rpc::kDisconnected);
    QVERIFY(QTest::qWaitFor([&] { return c.restarts() == 1; }, 5000));
    waitConnected(c);
    QVERIFY(!call(c, "echo", {{"text", "again"}}).error);
  }

  void circuitBreakerStopsReconnecting() {
    McpServerConfig cfg;
    cfg.name = "missing";
    cfg.command = (ws_ / "no-such-server").string();
    cfg.workspace = ws_.string();
    McpConnection::Options o = fastReconnect();
    o.reconnectBase = std::chrono::milliseconds(10);
    o.maxRestarts = 2;
    McpConnection c(cfg, od::infra::mcp::transportFactory(cfg, *sandbox_, *http_), o);
    c.connectToServer();
    QVERIFY2(QTest::qWaitFor([&] { return c.lastError().find("reconnect manually") != std::string::npos; }, 10000),
             c.lastError().c_str());
    QVERIFY(c.state() == McpConnection::State::Error);
    QCOMPARE(c.restarts(), 3);
  }

  void unsupportedProtocolVersionFailsClearly() {
    if (!sandboxUsable()) {
      QSKIP("platform sandbox not available");
    }
    const auto cfg = stdioConfig({"--protocol", "2024-11-05"});
    McpConnection c(cfg, od::infra::mcp::transportFactory(cfg, *sandbox_, *http_), fastReconnect());
    c.connectToServer();
    QVERIFY(QTest::qWaitFor([&] { return c.state() == McpConnection::State::Error; }, 15000));
    QVERIFY2(c.lastError().find("2024-11-05") != std::string::npos, c.lastError().c_str());
    QTest::qWait(200);
    QVERIFY(c.state() == McpConnection::State::Error);  // no reconnect loop
  }

  void httpConnectsWithSessionAndHeaders() {
    for (const bool sse : {false, true}) {
      od::test::MockMcpHttpServer server;
      server.sseReplies = sse;
      const auto cfg = httpConfig(server);
      McpConnection c(cfg, od::infra::mcp::transportFactory(cfg, *sandbox_, *http_), {});
      c.connectToServer();
      waitConnected(c);
      const auto r = call(c, "echo", {{"text", sse ? "sse" : "json"}});
      QVERIFY(!r.error);
      QCOMPARE(r.result["content"][0]["text"].get<std::string>(), "echo: " + std::string(sse ? "sse" : "json"));
      QVERIFY(contains(server.logic.seenMethods, "notifications/initialized"));
      const auto& last = server.seen.back();
      QCOMPARE(last.sessionHeader, QByteArray("mock-session-1"));
      QCOMPARE(last.protocolHeader, QByteArray("2025-06-18"));
      QCOMPARE(last.authorization, QByteArray("Bearer token-1"));
      c.disconnectFromServer();
      QVERIFY(QTest::qWaitFor([&] { return server.seen.back().method == "DELETE"; }, 5000));
    }
  }

  void timeoutSendsCancelled() {
    od::test::MockMcpHttpServer server;
    auto cfg = httpConfig(server);
    cfg.callTimeout = std::chrono::milliseconds(300);
    McpConnection c(cfg, od::infra::mcp::transportFactory(cfg, *sandbox_, *http_), {});
    c.connectToServer();
    waitConnected(c);
    const auto r = call(c, "slow", {{"ms", 3000}});
    QCOMPARE(r.error.code, rpc::kTimeout);
    QVERIFY(QTest::qWaitFor([&] { return contains(server.logic.seenMethods, "notifications/cancelled"); }, 5000));
    QVERIFY(c.state() == McpConnection::State::Connected);
  }

  void rateLimitRefusesExtraCalls() {
    od::test::MockMcpHttpServer server;
    auto cfg = httpConfig(server);
    cfg.maxCallsPerMinute = 2;
    McpConnection c(cfg, od::infra::mcp::transportFactory(cfg, *sandbox_, *http_), {});
    c.connectToServer();
    waitConnected(c);
    QVERIFY(!call(c, "echo", {{"text", "1"}}).error);
    QVERIFY(!call(c, "echo", {{"text", "2"}}).error);
    QCOMPARE(call(c, "echo", {{"text", "3"}}).error.code, rpc::kRateLimited);
  }

  // Acceptance: an untrusted server's tool never runs without the user's approval, a changed description asks again.
  void untrustedAndChangedToolsAsk() {
    od::test::MockMcpHttpServer server;
    server.sseReplies = true;  // list_changed travels in the tools/call event stream
    od::core::util::ManualClock clock;
    od::core::util::UuidV7Generator ids(clock, 3);
    od::core::events::EventBus bus(clock, ids, [](std::string_view t) { return std::string(t); });
    std::vector<od::core::events::ActivityEvent> events;
    connect(&bus, &od::core::events::EventBus::published, this,
            [&](const od::core::events::ActivityEvent& e) { events.push_back(e); });
    ToolRegistry registry;
    od::app::McpManager::Deps deps;
    deps.bus = &bus;
    deps.tools = &registry;
    deps.stateDir = ws_ / "state";
    fs::remove_all(deps.stateDir);
    auto* sandbox = sandbox_.get();
    auto* http = http_.get();
    deps.factoryFor = [sandbox, http](const McpServerConfig& c) {
      return od::infra::mcp::transportFactory(c, *sandbox, *http);
    };
    od::app::McpManager manager(deps);
    FakePrompter prompter;  // outlives the executor
    ToolExecutor exec(registry, bus, clock, nullptr, nullptr);
    exec.setPolicy({});
    exec.setPrompter(&prompter);

    const auto run = [&](const std::string& tool, json args) {
      auto out = std::make_shared<std::pair<bool, ToolResult>>();
      ToolCall call;
      call.id = "tu";
      call.toolName = tool;
      call.arguments = std::move(args);
      ToolContext context;
      context.taskId = "task-1";
      exec.run(call, context, false, [out](const ToolResult& r, bool) {
        out->first = true;
        out->second = r;
      });
      [&] { QVERIFY(QTest::qWaitFor([&] { return out->first; }, 15000)); }();
      return out->second;
    };
    const auto countCalls = [&] {
      return std::count(server.logic.seenMethods.begin(), server.logic.seenMethods.end(), "tools/call");
    };

    // Untrusted: even a read-only tool asks; denied means the server never sees the call.
    manager.configure(
        {{"servers", json::array({{{"name", "web"}, {"transport", "http"}, {"url", server.url().toStdString()}}})}},
        true);
    QVERIFY(QTest::qWaitFor(
        [&] { return registry.find("mcp__web__echo") && registry.find("mcp__web__echo")->offered(); }, 15000));
    const auto defs = registry.definitions();
    QVERIFY(std::any_of(defs.begin(), defs.end(), [](const auto& d) {
      return d.name == "mcp__web__echo" && d.description.find("untrusted") != std::string::npos;
    }));
    auto r = run("mcp__web__echo", {{"text", "x"}});
    QVERIFY(!r.ok);
    QCOMPARE(prompter.prompts.size(), std::size_t{1});
    QCOMPARE(prompter.prompts[0].call.qualifiedName(), std::string("mcp:web:echo"));
    QCOMPARE(countCalls(), 0L);
    // "Allow for this task" does not stick for an untrusted server: the next call asks again.
    prompter.answer = PromptAnswer::AllowTask;
    r = run("mcp__web__echo", {{"text", "x"}});
    QVERIFY(r.ok);
    QVERIFY(r.untrusted);
    QCOMPARE(r.text, std::string("echo: x"));
    QCOMPARE(countCalls(), 1L);
    QVERIFY(run("mcp__web__echo", {{"text", "x"}}).ok);
    QCOMPARE(prompter.prompts.size(), std::size_t{3});
    QVERIFY(std::any_of(events.begin(), events.end(), [](const auto& e) {
      return e.type == od::core::events::EventType::McpRequest && e.summary.find("tools/call") != std::string::npos;
    }));

    // Trusted: annotations count (read-only), and a task grant holds.
    manager.configure(
        {{"servers",
          json::array(
              {{{"name", "web"}, {"transport", "http"}, {"url", server.url().toStdString()}, {"trusted", true}}})}},
        true);
    QVERIFY(QTest::qWaitFor([&] { return manager.connectedCount() == 1; }, 15000));
    QVERIFY(QTest::qWaitFor([&] { return registry.find("mcp__web__echo")->offered(); }, 5000));
    prompter.prompts.clear();
    QVERIFY(run("mcp__web__echo", {{"text", "y"}}).ok);
    QCOMPARE(prompter.prompts.size(), std::size_t{1});
    QVERIFY(prompter.prompts[0].call.risk == RiskClass::Read);
    QVERIFY(run("mcp__web__echo", {{"text", "y"}}).ok);
    QCOMPARE(prompter.prompts.size(), std::size_t{1});

    // Rug pull: the description changes, so the next call asks and the panel warns, until the user approves.
    QVERIFY(run("mcp__web__mutate", json::object()).ok);  // ExternalSideEffect: asked and allowed
    QVERIFY(QTest::qWaitFor([&] { return !manager.servers().front().changedTools.empty(); }, 5000));
    QCOMPARE(manager.servers().front().changedTools.front(), std::string("echo"));
    prompter.prompts.clear();
    QVERIFY(run("mcp__web__echo", {{"text", "z"}}).ok);
    QCOMPARE(prompter.prompts.size(), std::size_t{1});
    QVERIFY2(prompter.prompts[0].verdictReason.find("changed") != std::string::npos,
             prompter.prompts[0].verdictReason.c_str());
    manager.approveChanges("web");
    prompter.prompts.clear();
    QVERIFY(run("mcp__web__echo", {{"text", "z"}}).ok);
    QVERIFY2(prompter.prompts.empty(), prompter.prompts.empty() ? "" : prompter.prompts[0].verdictReason.c_str());

    // Disconnected: the tool is no longer offered to models.
    manager.disconnect("web");
    QVERIFY(!registry.find("mcp__web__echo")->offered());
  }

  void importsClaudeDesktopConfig() {
    const json doc = {
        {"mcpServers",
         {{"files", {{"command", "npx"}, {"args", {"-y", "@modelcontextprotocol/server-filesystem", "/tmp"}}}},
          {"remote api", {{"url", "https://example.com/mcp"}, {"headers", {{"Authorization", "Bearer x"}}}}},
          {"broken", json::object()}}}};
    std::vector<std::string> problems;
    const auto out = od::app::McpManager::importClaudeDesktop(doc, problems);
    QCOMPARE(out.size(), std::size_t{2});
    QCOMPARE(out[0]["name"].get<std::string>(), std::string("files"));
    QCOMPARE(out[1]["name"].get<std::string>(), std::string("remote-api"));
    QCOMPARE(out[1]["transport"].get<std::string>(), std::string("http"));
    QVERIFY(!out[0]["trusted"].get<bool>());
    QCOMPARE(problems.size(), std::size_t{2});  // broken skipped, header secret warning
    // The result is valid config.
    for (const auto& s : out) {
      std::string error;
      QVERIFY2(od::app::McpManager::parseServer(s, json::object(), error).has_value(), error.c_str());
    }
  }
};

QTEST_GUILESS_MAIN(McpIntegrationTest)
#include "McpIntegrationTest.moc"
