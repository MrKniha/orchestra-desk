#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <vector>

#include <QSignalSpy>
#include <QTest>

#include "od/core/events/EventBus.hpp"
#include "od/core/tools/ToolExecutor.hpp"
#include "od/core/util/Clock.hpp"
#include "od/infra/net/HttpClient.hpp"
#include "od/infra/sandbox/Sandbox.hpp"
#include "od/infra/tools/BuiltinTools.hpp"

#include "../mock_provider/MockLlmServer.hpp"

namespace fs = std::filesystem;
using namespace od::core::tools;
using nlohmann::json;
using od::core::audit::AuditEntry;
using od::core::events::ActivityEvent;
using od::core::events::EventType;

namespace {

class FakePrompter final : public IPermissionPrompter {
 public:
  PromptAnswer answer = PromptAnswer::AllowOnce;
  bool hold = false;  // keep the prompt pending
  std::vector<PermissionPrompt> prompts;
  std::vector<std::function<void(PromptAnswer)>> pending;

  void ask(const PermissionPrompt& p, std::function<void(PromptAnswer)> done) override {
    prompts.push_back(p);
    if (hold) {
      pending.push_back(std::move(done));
    } else {
      done(answer);
    }
  }
  void cancelAll() override {
    for (auto& d : pending) {
      d(PromptAnswer::Deny);
    }
    pending.clear();
  }
};

struct Outcome {
  bool done = false;
  ToolResult result;
  bool stop = false;
};

}  // namespace

class ToolExecutorTest : public QObject {
  Q_OBJECT

  fs::path base_ = fs::temp_directory_path() / "od_tool_executor";
  fs::path ws_ = base_ / "ws";
  od::core::util::ManualClock clock_;
  od::core::util::UuidV7Generator ids_{clock_, 7};
  std::unique_ptr<od::core::events::EventBus> bus_;
  std::unique_ptr<od::infra::net::QtHttpClient> http_;
  std::unique_ptr<od::infra::sandbox::ISandbox> sandbox_ = od::infra::sandbox::makePlatformSandbox();
  ToolRegistry registry_;
  std::unique_ptr<ToolExecutor> exec_;
  FakePrompter prompter_;
  std::vector<AuditEntry> audit_;
  std::vector<ActivityEvent> events_;

  ToolContext context() {
    ToolContext c;
    c.roots = {ws_};
    c.backupDir = base_ / "backups";
    c.taskId = "conversation-1";
    return c;
  }

  Outcome call(const std::string& tool, json args, bool tainted = false) {
    ToolCall c;
    c.id = "tu_1";
    c.toolName = tool;
    c.arguments = std::move(args);
    auto out = std::make_shared<Outcome>();
    exec_->run(c, context(), tainted, [out](const ToolResult& r, bool stop) {
      out->done = true;
      out->result = r;
      out->stop = stop;
    });
    [&] { QVERIFY(QTest::qWaitFor([&] { return out->done; }, 20000)); }();
    return *out;
  }

  [[nodiscard]] bool hasEvent(EventType type) const {
    return std::any_of(events_.begin(), events_.end(), [type](const ActivityEvent& e) { return e.type == type; });
  }

 private slots:
  void init() {
    fs::remove_all(base_);
    fs::create_directories(ws_);
    std::ofstream(ws_ / "a.txt", std::ios::binary) << "one\ntwo\n";  // no CRLF on Windows
    bus_ =
        std::make_unique<od::core::events::EventBus>(clock_, ids_, [](std::string_view t) { return std::string(t); });
    connect(bus_.get(), &od::core::events::EventBus::published, this,
            [this](const ActivityEvent& e) { events_.push_back(e); });
    http_ = std::make_unique<od::infra::net::QtHttpClient>();
    registry_ = ToolRegistry();
    od::infra::tools::registerBuiltinTools(registry_, {sandbox_.get(), nullptr, [] { return false; }, http_.get()});
    exec_ = std::make_unique<ToolExecutor>(
        registry_, *bus_, clock_, [this](AuditEntry e) { audit_.push_back(e); }, nullptr);
    od::core::permissions::Policy policy;
    policy.workspaceRoots = {fs::weakly_canonical(ws_).generic_string()};
    exec_->setPolicy(policy);
    exec_->setPrompter(&prompter_);
    prompter_ = FakePrompter();
    audit_.clear();
    events_.clear();
  }

  void cleanup() {
    exec_.reset();
    http_.reset();
    bus_.reset();
    std::error_code ec;
    fs::remove_all(base_, ec);
  }

  void readsAreAllowedWithoutAsking() {
    const auto o = call("fs_read", {{"path", "a.txt"}});
    QVERIFY(o.result.ok);
    QCOMPARE(QString::fromStdString(o.result.text), QStringLiteral("one\ntwo\n"));
    QVERIFY(prompter_.prompts.empty());
    QCOMPARE(audit_.size(), std::size_t{1});
    QCOMPARE(QString::fromStdString(audit_[0].action), QStringLiteral("tool_call"));
    QVERIFY(hasEvent(EventType::ToolCall));
    QVERIFY(hasEvent(EventType::ToolResult));
  }

  void writeAsksShowsDiffBacksUpAndAudits() {
    const auto o = call("fs.write", {{"path", "a.txt"}, {"content", "one\nTWO\n"}});
    QVERIFY2(o.result.ok, o.result.text.c_str());
    QCOMPARE(prompter_.prompts.size(), std::size_t{1});
    const auto& preview = prompter_.prompts[0].prepared.preview;
    QVERIFY(preview["diff"].get<std::string>().find("-two\n+TWO\n") != std::string::npos);
    QVERIFY(!prompter_.prompts[0].agentGrantAllowed);  // no agent: the chat assistant
    std::ifstream f(ws_ / "a.txt");
    std::string content((std::istreambuf_iterator<char>(f)), {});
    QCOMPARE(QString::fromStdString(content), QStringLiteral("one\nTWO\n"));
    QVERIFY(fs::exists(o.result.details["backup"].get<std::string>()));
    QVERIFY(hasEvent(EventType::PermissionRequest));
    QVERIFY(hasEvent(EventType::PermissionDecision));
    QVERIFY(hasEvent(EventType::FileChange));
    // permission_decision + tool_call, chained by the repository later; content shortened, decision by the user.
    QCOMPARE(audit_.size(), std::size_t{2});
    QCOMPARE(QString::fromStdString(audit_[1].decisionSource), QStringLiteral("user: allow once"));
  }

  void denyKeepsTheFileAndDenyAndStopStopsTheAgent() {
    prompter_.answer = PromptAnswer::Deny;
    auto o = call("fs.write", {{"path", "b.txt"}, {"content", "x"}});
    QVERIFY(!o.result.ok);
    QVERIFY(!o.stop);
    QVERIFY(!fs::exists(ws_ / "b.txt"));
    prompter_.answer = PromptAnswer::DenyAndStop;
    o = call("fs.write", {{"path", "b.txt"}, {"content", "x"}});
    QVERIFY(o.stop);
    QCOMPARE(QString::fromStdString(audit_.back().result), QStringLiteral("denied"));
  }

  void allowForTaskIsRemembered() {
    prompter_.answer = PromptAnswer::AllowTask;
    QVERIFY(call("fs.write", {{"path", "c.txt"}, {"content", "1"}}).result.ok);
    QVERIFY(call("fs.write", {{"path", "c.txt"}, {"content", "2"}}).result.ok);
    QCOMPARE(prompter_.prompts.size(), std::size_t{1});
    QVERIFY(call("fs.write", {{"path", "d.txt"}, {"content", "2"}}).result.ok);  // other target asks again
    QCOMPARE(prompter_.prompts.size(), std::size_t{2});
  }

  void invalidPathsFailWithoutAsking() {
    auto o = call("fs.read", {{"path", "../outside.txt"}});
    QVERIFY(!o.result.ok);
    o = call("fs.write", {{"path", "/etc/passwd"}, {"content", "x"}});
    QVERIFY(!o.result.ok);
    QVERIFY(prompter_.prompts.empty());
    o = call("fs.delete", {{"path", "."}});
    QVERIFY(!o.result.ok);
    QVERIFY(fs::exists(ws_));
  }

  void taintForcesAskEvenWhenARuleAllows() {
    auto policy = exec_->policy();
    policy.rules.push_back(
        {.id = "allow-writes", .tool = "builtin:fs.write", .decision = od::core::permissions::Decision::Allow});
    exec_->setPolicy(policy);
    QVERIFY(call("fs.write", {{"path", "e.txt"}, {"content", "1"}}).result.ok);
    QVERIFY(prompter_.prompts.empty());
    QVERIFY(call("fs.write", {{"path", "e.txt"}, {"content", "2"}}, true).result.ok);
    QCOMPARE(prompter_.prompts.size(), std::size_t{1});
    QVERIFY(prompter_.prompts[0].verdictReason.find("untrusted") != std::string::npos);
  }

  void deleteBacksUpFirst() {
    fs::create_directories(ws_ / "dir");
    std::ofstream(ws_ / "dir" / "x.txt") << "x";
    const auto o = call("fs.delete", {{"path", "dir"}});
    QVERIFY2(o.result.ok, o.result.text.c_str());
    QVERIFY(!fs::exists(ws_ / "dir"));
    QVERIFY(fs::exists(fs::path(o.result.details["backup"].get<std::string>()) / "x.txt"));
    QCOMPARE(prompter_.prompts[0].prepared.preview["files"].size(), std::size_t{1});
  }

  void unknownToolIsDenied() {
    const auto o = call("rm_rf", json::object());
    QVERIFY(!o.result.ok);
    QVERIFY(o.result.text.find("unknown tool") != std::string::npos);
  }

  void killSwitchDeniesPendingPrompts() {
    prompter_.hold = true;
    ToolCall c;
    c.toolName = "fs.write";
    c.arguments = {{"path", "f.txt"}, {"content", "x"}};
    Outcome out;
    exec_->run(c, context(), false, [&](const ToolResult& r, bool) {
      out.done = true;
      out.result = r;
    });
    QVERIFY(QTest::qWaitFor([&] { return !prompter_.pending.empty(); }, 5000));
    exec_->cancelAll();
    QVERIFY(QTest::qWaitFor([&] { return out.done; }, 5000));
    QVERIFY(!out.result.ok);
    QVERIFY(!fs::exists(ws_ / "f.txt"));
  }

  void processRunsInTheSandbox() {
    if (!sandbox_->available()) {
      QSKIP("no OS sandbox here");
    }
    const auto o = call("process.run", {{"program", OD_SANDBOX_PROBE}, {"args", {"echo", "z-sandboxu"}}});
    QVERIFY2(o.result.ok, o.result.text.c_str());
    QVERIFY(o.result.text.find("z-sandboxu") != std::string::npos);
    QVERIFY(o.result.untrusted);
    QCOMPARE(prompter_.prompts.size(), std::size_t{1});
    QCOMPARE(QString::fromStdString(*prompter_.prompts[0].request.program),
             QString::fromStdString(fs::path(OD_SANDBOX_PROBE).filename().string()));
  }

  void fetchAsksPerDomainAndDoesNotFollowRedirects() {
    od::test::MockLlmServer server;
    od::test::MockLlmServer::Response moved;
    moved.status = 302;
    moved.headers = {{"Location", "https://elsewhere.example/"}};
    server.enqueue(moved);
    od::test::MockLlmServer::Response page;
    page.headers = {{"Content-Type", "text/plain"}};
    page.chunks = {"ahoj"};
    server.enqueue(page);
    const std::string base = server.baseUrl().toStdString();
    auto o = call("net.fetch", {{"url", base + "/a"}});
    QVERIFY(!o.result.ok);
    QVERIFY(o.result.text.find("elsewhere.example") != std::string::npos);
    QCOMPARE(QString::fromStdString(*prompter_.prompts[0].request.domain), QStringLiteral("127.0.0.1"));
    o = call("net.fetch", {{"url", base + "/b"}});
    QVERIFY2(o.result.ok, o.result.text.c_str());
    QVERIFY(o.result.text.find("ahoj") != std::string::npos);
    QVERIFY(o.result.untrusted);
    o = call("net.fetch", {{"url", "http://example.com/"}});
    QVERIFY(!o.result.ok);  // cleartext to a remote host
  }
};

int main(int argc, char** argv) {
  // Unbuffered, so a crash still leaves the log of the tests that ran (MSVC buffers a piped stdout fully).
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  QCoreApplication app(argc, argv);
  ToolExecutorTest test;
  try {
    return QTest::qExec(&test, argc, argv);
  } catch (const std::exception& e) {
    std::fprintf(stderr, "uncaught exception: %s\n", e.what());
    return 1;
  }
}
#include "ToolExecutorTest.moc"
