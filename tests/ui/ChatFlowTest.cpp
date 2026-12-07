#include <filesystem>

#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTest>

#include "od/core/providers/MockProvider.hpp"
#include "od/ui/SettingsDialog.hpp"
#include "od/ui/chat/Composer.hpp"

#include "AppContext.hpp"
#include "ChatController.hpp"

using od::app::ChatController;
using od::core::chat::Role;
using od::core::providers::MockProvider;

namespace {

template <typename Pred>
bool waitFor(Pred pred) {
  return QTest::qWaitFor(pred, 5000);  // QTRY_* trip -Wconversion on Qt 6.8
}

MockProvider scenario(const char* json) {
  return MockProvider(nlohmann::json::parse(json));
}

}  // namespace

class ChatFlowTest : public QObject {
  Q_OBJECT

 private:
  std::filesystem::path base_;
  std::unique_ptr<od::app::AppContext> ctx_;

  std::unique_ptr<ChatController> controller() {
    return std::make_unique<ChatController>(ctx_->dbWriter(), ctx_->dbReader(), ctx_->eventBus(), ctx_->clock(),
                                            ctx_->ids());
  }

 private slots:
  void init() {
    base_ = std::filesystem::temp_directory_path() / "od_chat_flow";
    std::filesystem::remove_all(base_);
    od::app::AppOptions opt;
    opt.dataDir = base_;
    opt.consoleLog = false;
    opt.useOsKeychain = false;
    opt.env = {};
    ctx_ = std::make_unique<od::app::AppContext>(opt);
  }

  void cleanup() {
    ctx_.reset();
    std::filesystem::remove_all(base_);
  }

  void streamsAnswerAndPersistsIt() {
    auto mock = scenario(R"({"intervalMs":1,"chunkChars":2,"responses":[{"steps":[{"text":"Dobrý deň"}]}]})");
    auto c = controller();
    c->setProvider(&mock, "mock-1");
    c->setGenerationOptions({"Buď stručný.", 0, 0});
    QSignalSpy generating(c.get(), &ChatController::generatingChanged);
    QSignalSpy first(c.get(), &ChatController::firstTokenReceived);
    c->sendUserMessage(QStringLiteral("Ahoj"));
    QVERIFY(c->isGenerating());
    QVERIFY(waitFor([&] { return !c->isGenerating(); }));
    QCOMPARE(generating.count(), 2);
    QCOMPARE(first.count(), 1);
    QCOMPARE(c->messages()->rows().size(), std::size_t{2});
    QVERIFY(c->messages()->rows()[1].message.role == Role::Assistant);
    QCOMPARE(c->messages()->rows()[1].message.text, std::string("Dobrý deň"));
    QCOMPARE(mock.requests().size(), std::size_t{1});
    QCOMPARE(mock.requests()[0].system, std::string("Buď stručný."));
    QCOMPARE(mock.requests()[0].messages.back().plainText(), std::string("Ahoj"));

    // A fresh controller reads both messages back from the database.
    const QString id = c->currentConversation();
    auto again = controller();
    again->openConversation(id);
    QVERIFY(waitFor([&] { return again->messages()->rows().size() == 2; }));
    QCOMPARE(again->messages()->rows()[1].message.model.value_or(""), std::string("mock-1"));
  }

  void secondTurnSendsHistory() {
    auto mock = scenario(R"({"intervalMs":1,"responses":[{"steps":[{"text":"A"}]},{"steps":[{"text":"B"}]}]})");
    auto c = controller();
    c->setProvider(&mock, "mock-1");
    c->sendUserMessage(QStringLiteral("1"));
    QVERIFY(waitFor([&] { return !c->isGenerating(); }));
    c->sendUserMessage(QStringLiteral("2"));
    QVERIFY(waitFor([&] { return !c->isGenerating(); }));
    QCOMPARE(mock.requests().size(), std::size_t{2});
    QCOMPARE(mock.requests()[1].messages.size(), std::size_t{3});  // user, assistant, user
    QCOMPARE(c->messages()->rows().back().message.text, std::string("B"));
  }

  void sendIsIgnoredWhileGenerating() {
    auto mock = scenario(R"({"intervalMs":20,"responses":[{"steps":[{"text":"pomaly pomaly"}]}]})");
    auto c = controller();
    c->setProvider(&mock, "mock-1");
    c->sendUserMessage(QStringLiteral("1"));
    c->sendUserMessage(QStringLiteral("2"));
    QCOMPARE(mock.requests().size(), std::size_t{1});
    c->stopGeneration();
  }

  void stopKeepsPartialAnswer() {
    auto mock =
        scenario(R"({"intervalMs":20,"chunkChars":1,"responses":[{"steps":[{"text":"abcdefghijklmnopqrstuvwxyz"}]}]})");
    auto c = controller();
    c->setProvider(&mock, "mock-1");
    c->sendUserMessage(QStringLiteral("abeceda"));
    QVERIFY(
        waitFor([&] { return c->messages()->rows().size() == 2 && !c->messages()->rows()[1].message.text.empty(); }));
    QTest::qWait(60);
    c->stopGeneration();
    QVERIFY(!c->isGenerating());
    const std::string partial = c->messages()->rows()[1].message.text;
    QVERIFY(!partial.empty());
    QVERIFY(partial.size() < 26);
    QTest::qWait(100);
    QCOMPARE(c->messages()->rows()[1].message.text, partial);
  }

  void errorWithoutTextLeavesNoAssistantMessage() {
    auto mock = scenario(R"({"intervalMs":1,"responses":[{"steps":[{"error":{"code":"auth","message":"bad key"}}]}]})");
    auto c = controller();
    c->setProvider(&mock, "mock-1");
    QSignalSpy errors(c.get(), &ChatController::generationError);
    c->sendUserMessage(QStringLiteral("Ahoj"));
    QVERIFY(waitFor([&] { return !c->isGenerating(); }));
    QCOMPARE(errors.count(), 1);
    QVERIFY(errors.at(0).at(0).toString().contains(QStringLiteral("API key")));
    QVERIFY(waitFor([&] { return c->messages()->rows().size() == 1; }));
    QVERIFY(c->messages()->rows()[0].message.role == Role::User);
  }

  void withoutProviderReportsError() {
    auto c = controller();
    QSignalSpy errors(c.get(), &ChatController::generationError);
    c->sendUserMessage(QStringLiteral("Ahoj"));
    QCOMPARE(errors.count(), 1);
    QVERIFY(!c->isGenerating());
  }

  void contextIsTruncatedVisibly() {
    auto mock = scenario(R"({"intervalMs":1})");
    auto c = controller();
    c->setProvider(&mock, "mock-1");
    c->setGenerationOptions({"", 10, 60});  // tiny budget
    QSignalSpy truncated(c.get(), &ChatController::contextTruncated);
    for (int i = 0; i < 3; ++i) {
      c->sendUserMessage(QString(120, QChar(u'a' + i)));
      QVERIFY(waitFor([&] { return !c->isGenerating(); }));
    }
    QVERIFY(truncated.count() >= 1);
    QCOMPARE(mock.requests().back().messages.size(), std::size_t{1});
  }

  void composerTurnsIntoStopButton() {
    od::ui::Composer composer;
    QSignalSpy sent(&composer, &od::ui::Composer::sendRequested);
    QSignalSpy stop(&composer, &od::ui::Composer::stopRequested);
    composer.setGenerating(true);
    composer.setText(QStringLiteral("ďalšia otázka"));
    QTest::keyClick(composer.editor(), Qt::Key_Return);
    QCOMPARE(sent.count(), 0);
    QVERIFY(composer.sendButton()->isEnabled());
    QTest::mouseClick(composer.sendButton(), Qt::LeftButton);
    QCOMPARE(stop.count(), 1);
    composer.setGenerating(false);
    QTest::keyClick(composer.editor(), Qt::Key_Return);
    QCOMPARE(sent.count(), 1);
  }

  void settingsDialogValidatesAndTracksKeys() {
    QVERIFY(od::ui::SettingsDialog::isSafeEndpoint(QStringLiteral("https://api.anthropic.com")));
    QVERIFY(od::ui::SettingsDialog::isSafeEndpoint(QStringLiteral("http://localhost:11434")));
    QVERIFY(od::ui::SettingsDialog::isSafeEndpoint(QStringLiteral("http://127.0.0.1:1234/v1")));
    QVERIFY(!od::ui::SettingsDialog::isSafeEndpoint(QStringLiteral("http://example.com")));
    QVERIFY(!od::ui::SettingsDialog::isSafeEndpoint(QStringLiteral("ftp://x")));

    od::ui::SettingsDialog d(
        {{QStringLiteral("anthropic"), QStringLiteral("Anthropic"), QStringLiteral("https://api.anthropic.com"),
          QStringLiteral("claude-opus-5-5"), true, true},
         {QStringLiteral("mock"), QStringLiteral("Mock"), {}, {}, false, false}},
        QStringLiteral("mock"), QStringLiteral("prompt"));
    QCOMPARE(d.activeProvider(), QStringLiteral("mock"));
    auto edits = d.findChildren<QLineEdit*>();
    QLineEdit* url = nullptr;
    QLineEdit* key = nullptr;
    for (auto* e : edits) {
      if (e->echoMode() == QLineEdit::Password) {
        key = e;
      } else if (e->text().startsWith(QStringLiteral("https://"))) {
        url = e;
      }
    }
    QVERIFY(url != nullptr && key != nullptr);
    QPushButton* ok = nullptr;
    for (auto* b : d.findChildren<QPushButton*>()) {
      if (b->text().contains(QStringLiteral("OK"))) {
        ok = b;
      }
    }
    QVERIFY(ok != nullptr);
    url->setText(QStringLiteral("http://example.com"));
    QVERIFY(!ok->isEnabled());
    url->setText(QStringLiteral("https://proxy.example.com"));
    QVERIFY(ok->isEnabled());
    QTest::keyClicks(key, QStringLiteral("sk-ant-new"));
    QCOMPARE(d.keyChanges().at(QStringLiteral("anthropic")), QStringLiteral("sk-ant-new"));
    QCOMPARE(d.providers()[0].baseUrl, QStringLiteral("https://proxy.example.com"));
    QCOMPARE(d.systemPrompt(), QStringLiteral("prompt"));
  }
};

QTEST_MAIN(ChatFlowTest)
#include "ChatFlowTest.moc"
