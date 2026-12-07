#include <memory>
#include <vector>

#include <QSignalSpy>
#include <QTest>
#include <QThread>

#include "od/core/providers/MockProvider.hpp"
#include "od/core/util/Inbox.hpp"
#include "od/infra/providers/HttpModelProvider.hpp"

#include "../mock_provider/MockLlmServer.hpp"

using namespace od::infra::providers;
using od::core::providers::ModelRequest;
using od::core::providers::StreamEvent;
using od::test::MockLlmServer;
using Kind = StreamEvent::Kind;
using namespace std::chrono_literals;

namespace {

QByteArray textStream(const QList<QByteArray>& parts) {
  QList<std::pair<QByteArray, QByteArray>> ev{
      {"message_start", R"({"type":"message_start","message":{"model":"claude-test","usage":{"input_tokens":3}}})"},
      {"content_block_start", R"({"type":"content_block_start","index":0,"content_block":{"type":"text","text":""}})"}};
  for (const auto& p : parts) {
    ev.append(std::pair<QByteArray, QByteArray>{
        "content_block_delta",
        R"({"type":"content_block_delta","index":0,"delta":{"type":"text_delta","text":")" + p + "\"}}"});
  }
  ev.append(std::pair<QByteArray, QByteArray>{"content_block_stop", R"({"type":"content_block_stop","index":0})"});
  ev.append(std::pair<QByteArray, QByteArray>{
      "message_delta", R"({"type":"message_delta","delta":{"stop_reason":"end_turn"},"usage":{"output_tokens":5}})"});
  ev.append(std::pair<QByteArray, QByteArray>{"message_stop", R"({"type":"message_stop"})"});
  return MockLlmServer::sse(ev);
}

// Splits a body into small chunks so the client sees fragmented packets.
QList<QByteArray> fragments(const QByteArray& body, qsizetype size) {
  QList<QByteArray> out;
  for (qsizetype i = 0; i < body.size(); i += size) {
    out.append(body.mid(i, size));
  }
  return out;
}

ModelRequest hello() {
  ModelRequest r;
  od::core::providers::ChatMessage m;
  m.content.push_back(od::core::providers::ContentBlock::textBlock("Ahoj"));
  r.messages.push_back(m);
  return r;
}

// QTRY_* macros trip -Wconversion on Qt 6.8, so wait explicitly.
template <typename Pred>
bool waitFor(Pred pred) {
  return QTest::qWaitFor(pred, 5000);
}

struct Collector {
  std::vector<StreamEvent> events;
  [[nodiscard]] bool done() const {
    return !events.empty() && (events.back().kind == Kind::MessageEnd || events.back().kind == Kind::Error);
  }
  [[nodiscard]] QString text() const {
    std::string t;
    for (const auto& e : events) {
      if (e.kind == Kind::TextDelta) {
        t += e.text;
      }
    }
    return QString::fromStdString(t);
  }
};

}  // namespace

class ProviderIntegrationTest : public QObject {
  Q_OBJECT

 private:
  std::unique_ptr<od::infra::net::QtHttpClient> client_;
  std::unique_ptr<MockLlmServer> server_;

  std::unique_ptr<HttpModelProvider> anthropic(od::core::providers::RetryPolicy retry = fastRetry()) {
    auto p = std::make_unique<HttpModelProvider>(
        *client_, makeAnthropicAdapter(),
        ProviderSettings{"anthropic", "Anthropic", server_->baseUrl().toStdString(), "claude-test", 0}, retry);
    p->setApiKey("sk-ant-api03-secret");
    return p;
  }

  static od::core::providers::RetryPolicy fastRetry() {
    od::core::providers::RetryPolicy r;
    r.baseDelay = 10ms;
    r.maxDelay = 20ms;
    r.maxAttempts = 3;
    return r;
  }

 private slots:
  void init() {
    client_ = std::make_unique<od::infra::net::QtHttpClient>();
    server_ = std::make_unique<MockLlmServer>();
    QVERIFY(server_->isListening());
  }

  void cleanup() {
    client_.reset();
    server_.reset();
  }

  void streamsFragmentedResponse() {
    MockLlmServer::Response r;
    r.chunks = fragments(textStream({"Dobr\\u00fd ", "de\\u0148", " \\ud83d\\ude00"}), 7);
    server_->enqueue(r);
    auto p = anthropic();
    Collector c;
    QObject context;
    p->stream(hello(), &context, [&](const StreamEvent& e) {
      QCOMPARE(QThread::currentThread(), context.thread());
      c.events.push_back(e);
    });
    QVERIFY(waitFor([&] { return c.done(); }));
    QCOMPARE(c.events.back().kind, Kind::MessageEnd);
    QCOMPARE(c.text(), QStringLiteral("Dobrý deň 😀"));
    QCOMPARE(server_->requests().size(), std::size_t{1});
    const auto& req = server_->requests()[0];
    QCOMPARE(req.path, QByteArray("/v1/messages"));
    QCOMPARE(req.headers.at("x-api-key"), QByteArray("sk-ant-api03-secret"));
    QCOMPARE(req.headers.at("anthropic-version"), QByteArray("2026-10-21"));
  }

  void retriesRateLimitThenSucceeds() {
    MockLlmServer::Response limited;
    limited.status = 429;
    limited.headers = {{"Content-Type", "application/json"}, {"retry-after", "0"}};
    limited.chunks = {R"({"type":"error","error":{"type":"rate_limit_error","message":"slow down"}})"};
    server_->enqueue(limited);
    MockLlmServer::Response ok;
    ok.chunks = {textStream({"ok"})};
    server_->enqueue(ok);
    auto p = anthropic();
    Collector c;
    QObject context;
    p->stream(hello(), &context, [&](const StreamEvent& e) { c.events.push_back(e); });
    QVERIFY(waitFor([&] { return c.done(); }));
    QCOMPARE(c.events.back().kind, Kind::MessageEnd);
    QCOMPARE(c.text(), QStringLiteral("ok"));
    QCOMPARE(server_->requests().size(), std::size_t{2});
  }

  void givesUpAfterMaxAttempts() {
    MockLlmServer::Response failing;
    failing.status = 500;
    failing.headers = {{"Content-Type", "application/json"}};
    failing.chunks = {R"({"error":{"message":"boom"}})"};
    server_->enqueue(failing);
    auto p = anthropic();
    Collector c;
    QObject context;
    p->stream(hello(), &context, [&](const StreamEvent& e) { c.events.push_back(e); });
    QVERIFY(waitFor([&] { return c.done(); }));
    QCOMPARE(c.events.size(), std::size_t{1});
    QCOMPARE(c.events.back().kind, Kind::Error);
    QCOMPARE(c.events.back().text, std::string("boom"));
    QCOMPARE(server_->requests().size(), std::size_t{3});
  }

  void doesNotRetryAfterOutputWasDelivered() {
    MockLlmServer::Response dropped;
    const QByteArray body = textStream({"partial"});
    dropped.chunks = {body.left(body.indexOf("content_block_stop"))};
    dropped.dropAfterChunks = true;
    server_->enqueue(dropped);
    auto p = anthropic();
    Collector c;
    QObject context;
    p->stream(hello(), &context, [&](const StreamEvent& e) { c.events.push_back(e); });
    QVERIFY(waitFor([&] { return c.done(); }));
    QCOMPARE(c.events.back().kind, Kind::Error);
    QCOMPARE(c.text(), QStringLiteral("partial"));
    QTest::qWait(100);
    QCOMPARE(server_->requests().size(), std::size_t{1});
  }

  void doesNotRetryAuthErrors() {
    MockLlmServer::Response denied;
    denied.status = 401;
    denied.headers = {{"Content-Type", "application/json"}};
    denied.chunks = {R"({"type":"error","error":{"type":"authentication_error","message":"invalid x-api-key"}})"};
    server_->enqueue(denied);
    auto p = anthropic();
    Collector c;
    QObject context;
    p->stream(hello(), &context, [&](const StreamEvent& e) { c.events.push_back(e); });
    QVERIFY(waitFor([&] { return c.done(); }));
    QCOMPARE(c.events.back().errorCode, std::string("auth"));
    QCOMPARE(server_->requests().size(), std::size_t{1});
  }

  void cancelStopsCallbacksAndClosesConnection() {
    MockLlmServer::Response slow;
    slow.chunks = fragments(textStream({"a", "b", "c", "d", "e", "f", "g", "h"}), 40);
    slow.chunkDelayMs = 50;
    server_->enqueue(slow);
    auto p = anthropic();
    Collector c;
    QObject context;
    const auto h = p->stream(hello(), &context, [&](const StreamEvent& e) { c.events.push_back(e); });
    QVERIFY(waitFor([&] { return !c.events.empty(); }));
    p->cancel(h);
    const std::size_t seen = c.events.size();
    QTest::qWait(300);
    QCOMPARE(c.events.size(), seen);
    QVERIFY(waitFor([&] { return server_->disconnectedEarly() == 1; }));
  }

  void destroyedContextGetsNoCallbacks() {
    MockLlmServer::Response r;
    r.chunks = {textStream({"x"})};
    server_->enqueue(r);
    auto p = anthropic();
    int calls = 0;
    {
      QObject context;
      p->stream(hello(), &context, [&](const StreamEvent&) { ++calls; });
    }
    QTest::qWait(200);
    QCOMPARE(calls, 0);
  }

  void rejectsCleartextRemoteEndpoints() {
    auto p = std::make_unique<HttpModelProvider>(*client_, makeOpenAiAdapter(),
                                                 ProviderSettings{"openai", "OpenAI", "http://example.com/v1", "m", 0});
    p->setApiKey("sk-secret");
    Collector c;
    QObject context;
    p->stream(hello(), &context, [&](const StreamEvent& e) { c.events.push_back(e); });
    QVERIFY(waitFor([&] { return c.done(); }));
    QCOMPARE(c.events.back().errorCode, std::string("invalid_request"));
  }

  void missingKeyFailsFastForRemoteProvider() {
    auto p = std::make_unique<HttpModelProvider>(
        *client_, makeAnthropicAdapter(),
        ProviderSettings{"anthropic", "Anthropic", "https://api.anthropic.com", "claude-test", 0});
    Collector c;
    QObject context;
    p->stream(hello(), &context, [&](const StreamEvent& e) { c.events.push_back(e); });
    QVERIFY(waitFor([&] { return c.done(); }));
    QCOMPARE(c.events.back().errorCode, std::string("auth"));
  }

  void listsModels() {
    MockLlmServer::Response r;
    r.headers = {{"Content-Type", "application/json"}};
    r.chunks = {R"({"data":[{"id":"claude-a","display_name":"A"},{"id":"claude-b","display_name":"B"}]})"};
    server_->enqueue(r);
    auto p = anthropic();
    std::vector<od::core::providers::ModelInfo> got;
    std::string error = "pending";
    QObject context;
    p->listModels(&context, [&](std::vector<od::core::providers::ModelInfo> m, std::string e) {
      got = std::move(m);
      error = std::move(e);
    });
    QVERIFY(waitFor([&] { return error != "pending"; }));
    QVERIFY(error.empty());
    QCOMPARE(got.size(), std::size_t{2});
    QCOMPARE(server_->requests()[0].method, QByteArray("GET"));
  }

  void ollamaStreamsNdjson() {
    MockLlmServer::Response r;
    r.headers = {{"Content-Type", "application/x-ndjson"}};
    r.chunks = fragments(R"({"model":"m","message":{"content":"Ahoj"},"done":false}
{"model":"m","message":{"content":"!"},"done":true,"eval_count":2}
)",
                         5);
    server_->enqueue(r);
    HttpModelProvider p(*client_, makeOllamaAdapter(),
                        ProviderSettings{"ollama", "Ollama", server_->baseUrl().toStdString(), "m", 0});
    Collector c;
    QObject context;
    p.stream(hello(), &context, [&](const StreamEvent& e) { c.events.push_back(e); });
    QVERIFY(waitFor([&] { return c.done(); }));
    QCOMPARE(c.text(), QStringLiteral("Ahoj!"));
    QVERIFY(!server_->requests()[0].headers.count("authorization"));
  }

  void mockProviderFollowsScenario() {
    od::core::providers::MockProvider p(nlohmann::json::parse(R"({
      "intervalMs": 1, "chunkChars": 3,
      "responses": [
        {"steps": [{"reasoning": true}, {"text": "Dobrý deň"}, {"toolUse": {"id": "t", "name": "fs_read", "input": {"p": 1}}}],
         "stopReason": "tool_use", "usage": {"input": 4, "output": 6}},
        {"steps": [{"error": {"code": "rate_limit", "message": "x", "retryable": true}}]}
      ]})"));
    Collector a;
    Collector b;
    QObject context;
    p.stream(hello(), &context, [&](const StreamEvent& e) { a.events.push_back(e); });
    QVERIFY(waitFor([&] { return a.done(); }));
    QCOMPARE(a.text(), QStringLiteral("Dobrý deň"));
    QCOMPARE(a.events.back().stopReason, std::string("tool_use"));
    p.stream(hello(), &context, [&](const StreamEvent& e) { b.events.push_back(e); });
    QVERIFY(waitFor([&] { return b.done(); }));
    QCOMPARE(b.events.back().errorCode, std::string("rate_limit"));
    QCOMPARE(p.requests().size(), std::size_t{2});

    Collector cancelled;
    const auto h = p.stream(hello(), &context, [&](const StreamEvent& e) { cancelled.events.push_back(e); });
    p.cancel(h);
    QTest::qWait(50);
    QVERIFY(cancelled.events.empty());
  }
  void inboxRunsPostsInOrderOnOwnerThread() {
    QObject owner;
    const auto inbox = od::core::util::Inbox::of(&owner);
    std::vector<int> seen;
    QThread* ranOn = nullptr;
    std::unique_ptr<QThread> poster(QThread::create([&inbox, &seen, &ranOn] {
      for (int i = 0; i < 100; ++i) {
        inbox.post([&seen, &ranOn, i] {
          ranOn = QThread::currentThread();
          seen.push_back(i);
        });
      }
    }));
    poster->start();
    QVERIFY(poster->wait(5000));
    QVERIFY(waitFor([&] { return seen.size() == 100; }));
    QCOMPARE(ranOn, QThread::currentThread());
    for (int i = 0; i < 100; ++i) {
      QCOMPARE(seen[static_cast<std::size_t>(i)], i);
    }
  }

  void inboxDropsPostsOnceOwnerIsGone() {
    auto owner = std::make_unique<QObject>();
    const auto inbox = od::core::util::Inbox::of(owner.get());
    QCOMPARE(od::core::util::Inbox::of(owner.get()).post([] {}), true);  // one inbox per owner
    bool ran = false;
    inbox.post([&ran] { ran = true; });
    owner.reset();  // pending post is dropped with the inbox
    QCOMPARE(inbox.post([&ran] { ran = true; }), false);
    QTest::qWait(20);
    QVERIFY(!ran);
  }
};

QTEST_GUILESS_MAIN(ProviderIntegrationTest)
#include "ProviderIntegrationTest.moc"
