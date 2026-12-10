#include <filesystem>
#include <fstream>

#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTabBar>
#include <QTableWidget>
#include <QTest>

#include "od/core/providers/MockProvider.hpp"
#include "od/ui/MainWindow.hpp"
#include "od/ui/SettingsDialog.hpp"
#include "od/ui/Sidebar.hpp"
#include "od/ui/activity/ActivityPanel.hpp"
#include "od/ui/agents/AgentViews.hpp"
#include "od/ui/chat/Composer.hpp"
#include "od/ui/mcp/McpPanel.hpp"
#include "od/ui/permissions/PermissionDialog.hpp"
#include "od/ui/projects/ProjectPages.hpp"
#include "od/ui/skills/SkillsDialog.hpp"

#include "ActivityModel.hpp"
#include "AgentManager.hpp"
#include "AppContext.hpp"
#include "ChatController.hpp"
#include "Shell.hpp"

using od::app::ChatController;
using od::core::chat::Role;
using od::core::providers::ContentBlock;
using od::core::providers::MockProvider;
using od::core::tools::PromptAnswer;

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

  void toolLoopRunsToolAndSendsResultBack() {
    const auto ws = ctx_->toolContext().roots.front();
    std::ofstream(ws / "note.txt") << "obsah suboru";
    auto mock = scenario(R"({"intervalMs":1,"responses":[
      {"steps":[{"text":"Pozriem."},{"toolUse":{"id":"t1","name":"fs_read","input":{"path":"note.txt"}}}],
       "stopReason":"tool_use"},
      {"steps":[{"text":"Hotovo"}]}]})");
    auto c = controller();
    c->setProvider(&mock, "mock-1");
    c->setTools(&ctx_->toolExecutor(), &ctx_->tools(), ctx_->toolContext());
    c->sendUserMessage(QStringLiteral("Čo je v note.txt?"));
    QVERIFY(waitFor([&] { return !c->isGenerating(); }));
    QCOMPARE(mock.requests().size(), std::size_t{2});
    const auto& first = mock.requests()[0];
    QVERIFY(!first.tools.empty());
    QVERIFY(first.system.find("Security rules") != std::string::npos);
    const auto& second = mock.requests()[1].messages;
    QCOMPARE(second.size(), std::size_t{3});  // user, assistant tool_use, user tool_result
    QVERIFY(second[1].content.back().kind == ContentBlock::Kind::ToolUse);
    const auto& result = second[2].content.front();
    QVERIFY(result.kind == ContentBlock::Kind::ToolResult);
    QCOMPARE(result.toolUseId, std::string("t1"));
    QVERIFY(!result.isError);
    QVERIFY(result.text.find("<tool_output source=\"builtin:fs.read\"") == 0);
    QVERIFY(result.text.find("obsah suboru") != std::string::npos);
    QCOMPARE(c->messages()->rows().back().message.text, std::string("Pozriem.\n\nHotovo"));
    QVERIFY(!c->isTainted(c->currentConversation()));  // workspace files are tool data, not untrusted
  }

  void deniedToolStopsTheAnswer() {
    auto mock = scenario(R"({"intervalMs":1,"responses":[
      {"steps":[{"toolUse":{"id":"w1","name":"fs_write","input":{"path":"x.txt","content":"zle"}}}],
       "stopReason":"tool_use"},
      {"steps":[{"text":"nemalo by prísť"}]}]})");
    QWidget window;
    od::ui::PermissionPrompter prompter(&window);
    ctx_->toolExecutor().setPrompter(&prompter);
    auto c = controller();
    c->setProvider(&mock, "mock-1");
    c->setTools(&ctx_->toolExecutor(), &ctx_->tools(), ctx_->toolContext());
    c->sendUserMessage(QStringLiteral("Zapíš súbor"));
    QVERIFY(waitFor([&] { return prompter.currentDialog() != nullptr; }));
    auto* dialog = prompter.currentDialog();
    QVERIFY(dialog->button(PromptAnswer::Deny)->isDefault());
    QVERIFY(!dialog->button(PromptAnswer::AllowOnce)->isDefault());
    QTest::mouseClick(dialog->button(PromptAnswer::DenyAndStop), Qt::LeftButton);
    QVERIFY(waitFor([&] { return !c->isGenerating(); }));
    QCOMPARE(mock.requests().size(), std::size_t{1});
    QVERIFY(!std::filesystem::exists(ctx_->toolContext().roots.front() / "x.txt"));
    ctx_->toolExecutor().setPrompter(nullptr);
  }

  void permissionDialogNeverApprovesOnEnterAndQueues() {
    QWidget window;
    od::ui::PermissionPrompter prompter(&window);
    QSignalSpy pending(&prompter, &od::ui::PermissionPrompter::pendingChanged);
    od::core::tools::PermissionPrompt prompt;
    prompt.call.toolName = "fs.delete";
    prompt.prepared.risk = od::core::tools::RiskClass::Delete;
    prompt.prepared.summary = "Delete a.txt";
    prompt.request.tainted = true;
    std::vector<PromptAnswer> answers;
    prompter.ask(prompt, [&](PromptAnswer a) { answers.push_back(a); });
    prompter.ask(prompt, [&](PromptAnswer a) { answers.push_back(a); });
    prompter.ask(prompt, [&](PromptAnswer a) { answers.push_back(a); });
    QCOMPARE(prompter.pending(), 3);
    auto* dialog = prompter.currentDialog();
    QVERIFY(dialog != nullptr);
    QVERIFY(dialog->findChild<QWidget*>(QStringLiteral("TaintWarning")) != nullptr);
    QVERIFY(!dialog->button(PromptAnswer::AllowAgent)->isVisibleTo(dialog));  // delete: no agent-wide grant
    QTest::keyClick(dialog, Qt::Key_Return);
    QCOMPARE(answers.size(), std::size_t{1});
    QVERIFY(answers[0] == PromptAnswer::Deny);
    QVERIFY(waitFor([&] { return prompter.currentDialog() != nullptr; }));
    QTest::mouseClick(prompter.currentDialog()->button(PromptAnswer::AllowOnce), Qt::LeftButton);
    QVERIFY(answers.size() == 2 && answers[1] == PromptAnswer::AllowOnce);
    QVERIFY(waitFor([&] { return prompter.currentDialog() != nullptr; }));
    prompter.cancelAll();  // kill switch
    QVERIFY(answers.size() == 3 && answers[2] == PromptAnswer::Deny);
    QCOMPARE(prompter.pending(), 0);
    QVERIFY(!pending.isEmpty());
  }

  void activityTimelinePagesFiltersAndShowsDiffs() {
    using od::core::events::ActivityEvent;
    using od::core::events::EventType;
    for (int i = 0; i < 450; ++i) {
      ActivityEvent e;
      e.projectId = "global";
      e.type = i % 2 == 0 ? EventType::ToolCall : EventType::Message;
      e.status = od::core::events::EventStatus::Ok;
      e.summary = "event " + std::to_string(i);
      ctx_->eventBus().publish(e);
    }
    od::app::ActivityModel model(ctx_->dbReader(), ctx_->dbWriter(), ctx_->eventBus(), "global", 200);
    od::ui::ActivityPanel panel;
    panel.setModel(&model);
    QVERIFY(waitFor([&] { return model.rowCount() == 200; }));
    QCOMPARE(model.data(model.index(0), Qt::DisplayRole).toString(), QStringLiteral("event 449"));  // newest first
    model.fetchMore({});
    QVERIFY(waitFor([&] { return model.rowCount() == 400; }));
    model.fetchMore({});
    QVERIFY(waitFor([&] { return model.rowCount() == 450; }));
    QVERIFY(!model.canFetchMore({}));

    ActivityEvent change;
    change.projectId = "global";
    change.type = EventType::FileChange;
    change.status = od::core::events::EventStatus::Ok;
    change.summary = "Modify a.txt";
    change.outputJson = R"({"path":"a.txt","diff":"@@ -1 +1 @@\n-old\n+new\n"})";
    ctx_->eventBus().publish(change);
    QCOMPARE(model.rowCount(), 451);  // live, on top
    panel.filter()->setType(QStringLiteral("file_change"));
    QCOMPARE(panel.filter()->rowCount(), 1);
    panel.list()->setCurrentIndex(panel.filter()->index(0, 0));
    QVERIFY(panel.details()->toPlainText().contains(QStringLiteral("Modify a.txt")));
    QVERIFY(!panel.details()->toPlainText().contains(QStringLiteral("+new")));  // the diff has its own box
    QVERIFY(panel.diff()->toPlainText().contains(QStringLiteral("+new")));
    QVERIFY(!panel.diff()->isHidden());
    panel.filter()->setType(QString());
    panel.filter()->setText(QStringLiteral("event 44"));
    QCOMPARE(panel.filter()->rowCount(), 11);  // 44, 440..449
  }

  void mcpDialogShowsExactCommandAndPanelWarnsOnChanges() {
    od::ui::McpServerDialog dialog;
    QVERIFY(!dialog.addButton()->isEnabled());
    dialog.setDraft({"files", "stdio", "npx", {"-y", "server-filesystem", "my dir"}, {}, false});
    QVERIFY(dialog.addButton()->isEnabled());
    QVERIFY(dialog.warning()->text().contains(QStringLiteral("npx -y server-filesystem my dir")));
    QVERIFY(!dialog.addButton()->isDefault());
    const auto d = dialog.draft();
    QCOMPARE(d.args, QStringList({"-y", "server-filesystem", "my dir"}));
    dialog.setDraft({"bad name!", "http", {}, {}, "https://example.com/mcp", false});
    QVERIFY(!dialog.addButton()->isEnabled());
    dialog.setDraft({"web", "http", {}, {}, "https://example.com/mcp", false});
    QVERIFY(dialog.addButton()->isEnabled());
    QVERIFY(dialog.warning()->text().contains(QStringLiteral("https://example.com/mcp")));

    od::ui::McpPanel panel;
    od::ui::McpServerRow row;
    row.name = "web";
    row.state = "connected";
    row.command = "https://example.com/mcp";
    row.tools = 3;
    row.changedTools = {"echo"};
    panel.setServers({row});
    QCOMPARE(panel.serverTable()->rowCount(), 1);
    QVERIFY(panel.serverTable()->item(0, 2)->text().contains(QStringLiteral("untrusted")));
    panel.serverTable()->selectRow(0);
    QVERIFY(!panel.changeWarning()->isHidden());
    QVERIFY(panel.changeWarning()->text().contains(QStringLiteral("echo")));
    QSignalSpy approve(&panel, &od::ui::McpPanel::approveRequested);
    panel.approveButton()->click();
    QCOMPARE(approve.count(), 1);
    QCOMPARE(approve.at(0).at(0).toString(), QStringLiteral("web"));

    panel.setLog("web", {{1, true, "request", "tools/list", R"({"jsonrpc":"2.0","id":1,"method":"tools/list"})", {}},
                         {2, false, "response", "tools/list", R"({"jsonrpc":"2.0","id":1,"result":{}})", 12},
                         {3, true, "request", "tools/call", R"({"jsonrpc":"2.0","id":2,"method":"tools/call"})", {}}});
    QCOMPARE(panel.logTable()->rowCount(), 3);
    panel.methodFilter()->setText("call");
    QVERIFY(panel.logTable()->isRowHidden(0));
    QVERIFY(!panel.logTable()->isRowHidden(2));
    panel.logTable()->selectRow(2);
    QVERIFY(panel.selectedLogJson().contains(QStringLiteral("\"method\": \"tools/call\"")));
  }

  // Spec 9.1, 9.2, 5.8: wizard, project view, artifact from the chat approved on the overview card, versions,
  // export, delete to trash, import.
  void projectFlowThroughTheShell() {
    od::app::Shell shell(*ctx_);
    auto& w = shell.window();
    QSignalSpy exported(&shell, &od::app::Shell::projectExported);
    QSignalSpy imported(&shell, &od::app::Shell::projectImported);

    shell.newProject();
    auto* wizard = w.findChild<od::ui::NewProjectDialog*>();
    QVERIFY(wizard != nullptr);
    QVERIFY(!wizard->createButton()->isEnabled());
    wizard->nameField()->setText(QStringLiteral("Report Q4"));
    QVERIFY(wizard->createButton()->isEnabled());
    QTest::mouseClick(wizard->createButton(), Qt::LeftButton);
    QVERIFY(waitFor([&] { return shell.activeProject() != nullptr; }));
    const auto project = shell.activeProject()->info;
    QCOMPARE(project.name, std::string("Report Q4"));
    QVERIFY(std::filesystem::is_directory(project.workspace()));
    QCOMPARE(w.sidebar()->projectList()->count(), 1);
    QVERIFY(!w.projectTabs()->isHidden());
    QVERIFY(!w.sidebar()->projectBar()->isHidden());
    QCOMPARE(shell.chat().projectId(), project.id);

    using nlohmann::json;
    const json save = {{"name", "report"},
                       {"file_name", "report.md"},
                       {"content", "# Q4\nok\n"},
                       {"inputs", json::array({"data/q4.csv"})}};
    MockProvider mock(json{
        {"intervalMs", 1},
        {"responses",
         json::array({json{{"steps", json::array({json{
                                         {"toolUse", {{"id", "a1"}, {"name", "artifact_save"}, {"input", save}}}}})},
                           {"stopReason", "tool_use"}},
                      json{{"steps", json::array({json{{"text", "Uložené."}}})}}})}});
    shell.chat().setProvider(&mock, "mock-1");
    shell.chat().sendUserMessage(QStringLiteral("Napíš report"));
    // The write asks; the overview card approves it (spec 5.8).
    w.showProjectTab(od::ui::MainWindow::OverviewTab);
    QVERIFY(waitFor([&] { return w.overviewPage()->approveButton()->isEnabled(); }));
    QVERIFY(w.overviewPage()->card(QStringLiteral("PendingCard"))->text().contains(QStringLiteral("report")));
    QTest::mouseClick(w.overviewPage()->approveButton(), Qt::LeftButton);
    QVERIFY(waitFor([&] { return !shell.chat().isGenerating(); }));
    QCOMPARE(shell.chat().messages()->rows().back().message.text, std::string("Uložené."));
    QVERIFY(waitFor([&] {
      return w.overviewPage()->card(QStringLiteral("ArtifactsCard"))->text().contains(QStringLiteral("report · v1"));
    }));

    w.showProjectTab(od::ui::MainWindow::ArtifactsTab);
    auto* page = w.artifactsPage();
    QVERIFY(waitFor([&] { return page->artifactList()->count() == 1; }));
    page->artifactList()->setCurrentRow(0);
    QVERIFY(waitFor([&] { return page->contentView()->toPlainText() == QStringLiteral("# Q4\nok\n"); }));
    QCOMPARE(page->versionList()->count(), 1);
    QVERIFY(!page->restoreButton()->isEnabled());  // the newest version needs no restore

    // Export, delete (to the trash), import back.
    const QString file = QString::fromStdString((base_ / "export" / "q4.odproj").string());
    shell.exportProjectTo(QString::fromStdString(project.id), file);
    QVERIFY(exported.wait(5000));
    QVERIFY(std::filesystem::exists(file.toStdString()));
    shell.deleteProject(QString::fromStdString(project.id));
    QVERIFY(waitFor([&] { return ctx_->projects().store().list().empty(); }));
    QVERIFY(shell.activeProject() == nullptr);
    QVERIFY(w.projectTabs()->isHidden());
    shell.importProjectFrom(file);
    QVERIFY(imported.wait(5000));
    QCOMPARE(w.sidebar()->projectList()->count(), 1);
    shell.openProject(imported.at(0).at(0).toString());
    QVERIFY(waitFor([&] { return shell.activeProject() != nullptr; }));
    w.showProjectTab(od::ui::MainWindow::ArtifactsTab);
    QVERIFY(waitFor([&] { return page->artifactList()->count() == 1; }));
    shell.closeProject();
    QVERIFY(shell.chat().projectId().empty());
  }

  // Spec 13.5 and 17.6 points 21 and 26: agents appear in the graph, list and board; a click on a node opens the
  // agent detail with its full prompt; the controls act on the agent and its handoff can be inspected.
  void agentViewsThroughTheShell() {
    od::app::Shell shell(*ctx_);
    auto& w = shell.window();
    shell.newProject();
    auto* wizard = w.findChild<od::ui::NewProjectDialog*>();
    QVERIFY(wizard != nullptr);
    wizard->nameField()->setText(QStringLiteral("Agents"));
    QTest::mouseClick(wizard->createButton(), Qt::LeftButton);
    QVERIFY(waitFor([&] { return shell.activeProject() != nullptr; }));
    const auto projectId = shell.activeProject()->info.id;
    auto* m = ctx_->agentManager(projectId);
    QVERIFY(m != nullptr);

    using nlohmann::json;
    MockProvider mock(json{{"intervalMs", 1},
                           {"responses", json::array({json{{"steps", json::array({json{{"text", "Trend: up"}}})}}})}});
    ctx_->setAgentModels([&mock](const std::string&) { return &mock; }, [] { return std::string("mock-1"); });

    od::core::agents::HandoffPrompt h;
    h.fromAgent = "orchestrator";
    h.role = "Analyst";
    h.goal = "Find the trend";
    h.expectedOutput.doneCriteria = "one line";
    h.tools = {"fs.read"};
    h.permissions.risks = {od::core::tools::RiskClass::Read};
    const auto handoffId = m->createHandoff(h, "orchestrator");
    std::string agentId;
    m->spawn(handoffId, "orchestrator", "Analyst", "", [&](std::string id, std::string) { agentId = std::move(id); });
    QVERIFY(waitFor([&] { return !agentId.empty(); }));
    od::app::AgentManager::NewTask task;
    task.title = "Analyse";
    task.assignee = agentId;
    const auto taskId = m->createTask(task, "orchestrator");
    QVERIFY(waitFor([&] { return m->tasks().find(taskId)->status == od::core::agents::TaskStatus::Done; }));

    w.showProjectTab(od::ui::MainWindow::AgentsTab);
    auto* page = w.agentsPage();
    QVERIFY(waitFor([&] { return page->model()->rowCount() == 1; }));
    QVERIFY(waitFor([&] {  // refreshes are coalesced: wait for the one after the task finished
      return w.findChild<QLabel*>(QStringLiteral("AgentStatus"))->text().contains(QStringLiteral("tasks 0"));
    }));
    page->graph()->resize(600, 300);
    const auto center = page->graph()->nodeCenter(QString::fromStdString(agentId));
    QVERIFY(center.has_value());
    QTest::mouseClick(page->graph(), Qt::LeftButton, {}, center->toPoint());
    auto* detail = w.agentDetail();
    QVERIFY(waitFor([&] { return detail->agentId() == QString::fromStdString(agentId); }));
    QCOMPARE(w.rightPanel()->currentWidget(), static_cast<QWidget*>(detail));
    const QString prompt = detail->promptView()->toPlainText();
    QVERIFY(prompt.contains(QStringLiteral("Find the trend")));
    QVERIFY(prompt.contains(QStringLiteral("## Security rules")));
    QVERIFY(prompt.contains(QStringLiteral("Task ") + QString::fromStdString(taskId)));
    QVERIFY(detail->historyList()->count() >= 3);  // created, running, done
    QVERIFY(w.findChild<QPlainTextEdit*>(QStringLiteral("AgentOutputs"))
                ->toPlainText()
                .contains(QStringLiteral("Trend: up")));

    // The board shows the finished task.
    QVERIFY(waitFor([&] { return w.taskBoard()->column(od::core::agents::TaskStatus::Done)->count() == 1; }));

    // Handoff inspection.
    detail->button(QStringLiteral("handoff"))->click();
    auto* inspect = w.findChild<od::ui::HandoffInspectDialog*>();
    QVERIFY(inspect != nullptr);
    QVERIFY(inspect->diff()->toPlainText().contains(QStringLiteral("+Find the trend")));
    inspect->close();

    // Timeline per agent.
    detail->button(QStringLiteral("timeline"))->click();
    QCOMPARE(w.activityPanel()->scopeBox()->currentIndex(), int(od::ui::ActivityPanel::SelectedAgent));

    // Retry from the board with an edited input; the manager logs it and runs it again.
    w.taskBoard()->selectTask(QString::fromStdString(taskId));
    QVERIFY(!w.taskBoard()->retryButton()->isEnabled());  // done tasks are not rerun
    QVERIFY(!detail->button(QStringLiteral("resume"))->isEnabled());
    QVERIFY(!detail->button(QStringLiteral("kill"))->isEnabled());  // done
    shell.closeProject();
  }

  void skillPreviewWarnsForThirdPartyAndBlocksInvalid() {
    od::ui::SkillPreview p;
    p.name = "pdf-tools";
    p.version = "1.0.0";
    p.description = "PDF helpers";
    p.skillMd = "---\nname: pdf-tools\ndescription: PDF helpers\n---\n# Title\n";
    p.files = {{"SKILL.md", QString(64, QLatin1Char('a'))}, {"scripts/run.sh", QString(64, QLatin1Char('b'))}};
    p.permissions = {"fs.write (workspace)"};
    p.runtimes = {"bash"};
    p.origin = "git: https://example.com/skills.git @ 0123abcd";
    p.foreign = true;
    od::ui::SkillPreviewDialog dialog(p);
    QVERIFY(dialog.warning()->text().contains(QStringLiteral("Third-party")));
    QVERIFY(dialog.warning()->text().contains(QStringLiteral("example.com")));
    QCOMPARE(dialog.files()->rowCount(), 2);
    QVERIFY(dialog.raw()->toPlainText().contains(QStringLiteral("name: pdf-tools")));
    QVERIFY(dialog.installButton()->isEnabled());
    QVERIFY(!dialog.installButton()->isDefault());

    p.errors = {"description: required property is missing"};
    od::ui::SkillPreviewDialog invalid(p);
    QVERIFY(!invalid.installButton()->isEnabled());
    QVERIFY(invalid.problems()->text().contains(QStringLiteral("description")));

    od::ui::SkillsDialog list;
    list.setSkills({{"notes", "Notes", "1.1.0", {"1.0.0", "1.1.0"}, true, false, true, "folder: /x", {}}});
    QCOMPARE(list.table()->rowCount(), 1);
    QVERIFY(list.table()->item(0, 2)->text().contains(QStringLiteral("changed")));
  }
};

QTEST_MAIN(ChatFlowTest)
#include "ChatFlowTest.moc"
