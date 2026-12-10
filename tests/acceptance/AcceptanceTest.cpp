// M12 acceptance checks that need the whole app over real HTTP (spec 17).
//   12: thinking/reasoning content from a provider never reaches the UI, the timeline, or the database.
#include <filesystem>
#include <fstream>
#include <iterator>

#include <QEventLoop>
#include <QTest>
#include <QTimer>

#include "od/core/events/EventBus.hpp"
#include "od/infra/db/DbWriteQueue.hpp"
#include "od/infra/net/HttpClient.hpp"
#include "od/infra/providers/Adapters.hpp"
#include "od/infra/providers/HttpModelProvider.hpp"

#include "../mock_provider/MockLlmServer.hpp"
#include "AppContext.hpp"
#include "ChatController.hpp"
#include "ChatModels.hpp"
#include "Shell.hpp"

using od::test::MockLlmServer;
namespace fs = std::filesystem;

namespace {

constexpr const char* kThought = "PRIVATE-CHAIN-OF-THOUGHT-7f3a";

QByteArray thinkingStream() {
  const QByteArray thought(kThought);
  return MockLlmServer::sse({
      {"message_start",
       "{\"type\":\"message_start\",\"message\":{\"model\":\"claude-test\",\"usage\":{\"input_tokens\":3}}}"},
      {"content_block_start",
       "{\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"thinking\",\"thinking\":\"\"}}"},
      {"content_block_delta",
       "{\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"thinking_delta\",\"thinking\":\"" +
           thought + "\"}}"},
      {"content_block_delta",
       "{\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"signature_delta\",\"signature\":\"sig\"}}"},
      {"content_block_stop", "{\"type\":\"content_block_stop\",\"index\":0}"},
      {"content_block_start",
       "{\"type\":\"content_block_start\",\"index\":1,\"content_block\":{\"type\":\"redacted_thinking\",\"data\":\"" +
           thought + "\"}}"},
      {"content_block_stop", "{\"type\":\"content_block_stop\",\"index\":1}"},
      {"content_block_start",
       "{\"type\":\"content_block_start\",\"index\":2,\"content_block\":{\"type\":\"text\",\"text\":\"\"}}"},
      {"content_block_delta",
       "{\"type\":\"content_block_delta\",\"index\":2,\"delta\":{\"type\":\"text_delta\",\"text\":\"Visible "
       "answer\"}}"},
      {"content_block_stop", "{\"type\":\"content_block_stop\",\"index\":2}"},
      {"message_delta",
       "{\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\"},\"usage\":{\"output_tokens\":5}}"},
      {"message_stop", "{\"type\":\"message_stop\"}"},
  });
}

bool fileContains(const fs::path& p, const std::string& needle) {
  std::ifstream in(p, std::ios::binary);
  const std::string bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  return bytes.find(needle) != std::string::npos;
}

}  // namespace

class AcceptanceTest : public QObject {
  Q_OBJECT

 private slots:
  void thinkingIsNeverShownOrStored() {
    const fs::path base = fs::temp_directory_path() / "od_acceptance_thinking";
    fs::remove_all(base);
    {
      od::app::AppOptions opt;
      opt.dataDir = base / "data";
      opt.configDir = base / "config";
      opt.consoleLog = false;
      opt.useOsKeychain = false;
      opt.env = {};
      od::app::AppContext ctx(opt);
      od::app::Shell shell(ctx);
      shell.show();

      MockLlmServer server;
      MockLlmServer::Response r;
      r.chunks = {thinkingStream()};
      server.enqueue(r);
      od::infra::net::QtHttpClient http;
      od::infra::providers::HttpModelProvider provider(
          http, od::infra::providers::makeAnthropicAdapter(),
          {"anthropic", "Anthropic", server.baseUrl().toStdString(), "claude-test", 0});
      provider.setApiKey("sk-ant-api03-acceptance");

      std::vector<od::core::events::ActivityEvent> events;
      connect(&ctx.eventBus(), &od::core::events::EventBus::published, this,
              [&](const od::core::events::ActivityEvent& e) { events.push_back(e); });

      shell.chat().setProvider(&provider, "claude-test");
      QEventLoop loop;
      connect(&shell.chat(), &od::app::ChatController::generatingChanged, &loop, [&loop](bool on) {
        if (!on) loop.quit();
      });
      QTimer::singleShot(15000, &loop, &QEventLoop::quit);
      shell.chat().sendUserMessage(QStringLiteral("Think, then answer"));
      loop.exec();
      shell.chat().setProvider(nullptr, {});

      const auto& rows = shell.chat().messages()->rows();
      QCOMPARE(rows.size(), std::size_t{2});
      QCOMPARE(rows[1].message.text, std::string("Visible answer"));
      for (const auto& row : rows) {
        QVERIFY(row.message.text.find(kThought) == std::string::npos);
      }
      bool reasoned = false;
      for (const auto& e : events) {
        reasoned = reasoned || e.summary == "Model reasoned";
        QVERIFY(e.summary.find(kThought) == std::string::npos);
        QVERIFY(e.inputJson.find(kThought) == std::string::npos);
        QVERIFY(e.outputJson.find(kThought) == std::string::npos);
      }
      QVERIFY(reasoned);  // only the neutral marker shows that the model reasoned
      ctx.dbWriter().flush();
    }
    // Nothing on disk either: database (with WAL) and logs.
    for (const auto& entry : fs::recursive_directory_iterator(base)) {
      if (entry.is_regular_file()) {
        QVERIFY2(!fileContains(entry.path(), kThought), entry.path().string().c_str());
      }
    }
    fs::remove_all(base);
  }
};

QTEST_MAIN(AcceptanceTest)
#include "AcceptanceTest.moc"
