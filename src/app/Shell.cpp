#include "Shell.hpp"

#include <QApplication>
#include <QFile>
#include <QPointer>
#include <QSettings>
#include <QSplitter>
#include <QThreadPool>
#include <QTimer>

#include "od/core/providers/Provider.hpp"
#include "od/core/util/Inbox.hpp"
#include "od/infra/skills/SkillTools.hpp"
#include "od/ui/AboutDialog.hpp"
#include "od/ui/MainWindow.hpp"
#include "od/ui/SettingsDialog.hpp"
#include "od/ui/Sidebar.hpp"
#include "od/ui/activity/ActivityPanel.hpp"
#include "od/ui/chat/ChatView.hpp"
#include "od/ui/chat/Composer.hpp"
#include "od/ui/mascot/Mascot.hpp"
#include "od/ui/mcp/McpPanel.hpp"
#include "od/ui/permissions/PermissionDialog.hpp"
#include "od/ui/skills/SkillsDialog.hpp"
#include "od/ui/theme/Theme.hpp"

#include "ActivityModel.hpp"
#include "AgentManager.hpp"
#include "AppContext.hpp"
#include "ChatController.hpp"
#include "ProviderService.hpp"
#include "UiWatchdog.hpp"
#include "UpdateManager.hpp"

namespace od::app {

Shell::Shell(AppContext& context, QObject* parent)
    : QObject(parent),
      context_(context),
      theme_(std::make_unique<ui::ThemeManager>()),
      chat_(std::make_unique<ChatController>(context.dbWriter(), context.dbReader(), context.eventBus(),
                                             context.clock(), context.ids())),
      providers_(std::make_unique<ProviderService>(context)),
      window_(std::make_unique<ui::MainWindow>()) {
  auto& w = *window_;
  auto& c = *chat_;
  w.setConversationModel(c.conversations());
  w.setChatModel(c.messages());

  // Theme (spec 5.12): config value, runtime toggle, persisted off the GUI thread.
  connect(theme_.get(), &ui::ThemeManager::themeChanged, &w, [this] { window_->setTokens(theme_->tokens()); });
  theme_->setMode(ui::ThemeManager::modeFromString(
      QString::fromStdString(context_.config().get<std::string>("/appearance/theme"))));
  connect(w.sidebar(), &ui::Sidebar::themeToggleRequested, this, [this] {
    theme_->toggle();
    persistConfig("/appearance/theme", ui::ThemeManager::toString(theme_->mode()));
  });

  const bool reduced = context_.config().get<std::string>("/appearance/reducedMotion") == "on";
  for (auto* m : {w.sidebar()->mascot(), w.bigMascot()}) {
    m->animator().setReducedMotion(reduced);
  }

  // Chat flow.
  connect(&w, &ui::MainWindow::newChatRequested, &c, &ChatController::newChat);
  connect(w.sidebar(), &ui::Sidebar::conversationActivated, &c, &ChatController::openConversation);
  connect(w.sidebar(), &ui::Sidebar::renameRequested, &c, &ChatController::renameConversation);
  connect(w.sidebar(), &ui::Sidebar::pinRequested, &c, &ChatController::setPinned);
  connect(w.sidebar(), &ui::Sidebar::deleteRequested, &c, &ChatController::deleteConversation);
  connect(w.sidebar(), &ui::Sidebar::searchRequested, &c, &ChatController::search);
  connect(&c, &ChatController::searchResults, w.sidebar(), &ui::Sidebar::setSearchResults);
  connect(w.composer(), &ui::Composer::sendRequested, &c, &ChatController::sendUserMessage);
  connect(w.composer(), &ui::Composer::editSubmitted, &c, &ChatController::editAndResend);
  connect(w.chatView(), &ui::ChatView::branchSwitchRequested, &c, &ChatController::switchBranch);
  connect(&c, &ChatController::currentConversationChanged, this, [this](const QString& id) {
    window_->sidebar()->selectConversation(id);
    window_->showEmptyState(id.isEmpty());
    window_->composer()->editor()->setFocus();
  });
  connect(c.messages(), &QAbstractItemModel::rowsInserted, this, [this] { window_->showEmptyState(false); });
  connect(w.composer(), &ui::Composer::typingChanged, this, [this](bool typing) {
    mascot_.typing = typing;
    updateMascot();
  });
  connect(&c, &ChatController::storageError, this,
          [this](const QString& e) { context_.logger()->error("storage: {}", e.toStdString()); });
  // Model answers (M3).
  connect(providers_.get(), &ProviderService::changed, this, &Shell::applyProvider);
  connect(providers_.get(), &ProviderService::problem, this, [this](const QString& m) { window_->showNotice(m); });
  connect(w.composer(), &ui::Composer::stopRequested, &c, &ChatController::stopGeneration);
  connect(&c, &ChatController::generatingChanged, this, [this](bool generating) {
    window_->composer()->setGenerating(generating);
    if (generating) {
      mascot_.error = false;
    } else {
      mascot_.succeeded = !mascot_.error;  // a moment of success, then idle
      mascot_.toolsRunning = false;
    }
    mascot_.generating = generating;
    updateMascot();
  });
  connect(&c, &ChatController::generationError, this, [this](const QString& message) {
    window_->showNotice(message, 15000);
    mascot_.error = true;
    updateMascot();
  });
  connect(&c, &ChatController::contextTruncated, this, [this](int dropped) {
    window_->showNotice(tr("Context truncated: %n older message(s) were not sent to the model.", nullptr, dropped));
  });
  connect(&w, &ui::MainWindow::settingsRequested, this, &Shell::openSettings);
  connect(&w, &ui::MainWindow::skillsRequested, this, &Shell::openSkills);
  if (!context_.options().safeMode) {
    c.setSystemContext([this] { return infra::skills::skillCatalog(context_.skills()); });
  }
  connect(&w, &ui::MainWindow::killSwitchRequested, this, [this] {
    chat_->stopGeneration();
    context_.killSwitch();
    window_->showNotice(tr("Kill switch: all requests and tools stopped."));
  });

  // Tools and permissions (M4). Dialogs open with QDialog::open(), so the window stays usable.
  prompter_ = new ui::PermissionPrompter(&w);
  prompter_->setTimeoutSec(context_.config().get<int>("/security/permissionTimeoutSec"));
  context_.toolExecutor().setPrompter(prompter_);
  connect(prompter_, &ui::PermissionPrompter::pendingChanged, &w, &ui::MainWindow::setPendingPermissions);
  connect(&w, &ui::MainWindow::pendingPermissionsClicked, this, [this] {
    if (auto* d = prompter_->currentDialog()) {
      d->raise();
      d->activateWindow();
    }
  });
  activity_ = std::make_unique<ActivityModel>(context_.dbReader(), context_.dbWriter(), context_.eventBus());
  w.activityPanel()->setModel(activity_.get());
  c.setTools(&context_.toolExecutor(), &context_.tools(), context_.toolContext());
  c.updateScope(context_.toolContext(), globalToolFilter(), {});
  connect(&c, &ChatController::toolStarted, this, [this] {
    mascot_.toolsRunning = true;
    updateMascot();
  });
  connect(prompter_, &ui::PermissionPrompter::pendingChanged, this, [this](int count) {
    mascot_.pendingApprovals = count;
    updateMascot();
  });
  applyProvider();
  providers_->loadKeys();
  wireMcp();
  wireProjects();
  wireAgents();
  if (UiWatchdog::wanted()) {
    auto logger = context_.logger();
    watchdog_ = std::make_unique<UiWatchdog>([logger](const UiWatchdog::Stall& s) {
      logger->warn("UI thread blocked for {} ms{}{}", s.ms, s.stack.empty() ? "" : "\n", s.stack);
    });
  }

  makeUpdater();
  if (context_.options().safeMode) {
    window_->setWindowTitle(window_->windowTitle() + tr(" – safe mode"));
  }

  // Splitter widths survive restarts (spec 5.1).
  QSettings settings;
  w.splitter()->restoreState(settings.value(QStringLiteral("ui/splitter")).toByteArray());
  connect(w.splitter(), &QSplitter::splitterMoved, this,
          [this] { QSettings().setValue(QStringLiteral("ui/splitter"), window_->splitter()->saveState()); });

  c.loadConversations();
}

Shell::~Shell() {
  updates_.reset();  // before the window its dialogs belong to
  watchdog_.reset();
  chat_->stopGeneration();
  detachAgents();  // the managers outlive the window their dialogs belong to
  disconnect(&context_.eventBus(), nullptr, this, nullptr);
  // Pending prompts answer Deny now, while the window that shows their count is still whole.
  prompter_->cancelAll();
  disconnect(prompter_, nullptr, nullptr, nullptr);
  disconnect(&context_.mcp(), nullptr, this, nullptr);
  context_.toolExecutor().setPrompter(nullptr);  // the prompter dies with the window
}

void Shell::show() {
  window_->show();
  if (context_.options().safeMode) {
    window_->showNotice(tr("Safe mode: MCP servers and skills are off."), 15000);
  }
  if (!context_.options().interactive) {
    return;
  }
  if (!context_.config().get<bool>("/general/onboarded")) {
    openOnboarding();
  } else if (context_.config().get<bool>("/updates/autoCheck") && updates_->configured()) {
    // Deferred so the first paint is not delayed (spec 12.6).
    QTimer::singleShot(5000, this, [this] { updates_->check(); });
  }
}

void Shell::makeUpdater() {
  updates_ = std::make_unique<UpdateManager>(
      context_.http(),
      UpdateManager::fromConfig(context_.config(), QString::fromStdString((context_.dataDir() / "updates").string())));
  connect(updates_.get(), &UpdateManager::checkFinished, this, [this](bool offered, const QString& message) {
    if (offered) {
      showUpdate();
    } else if (manualCheck_) {
      window_->showNotice(message);
    }
    manualCheck_ = false;
  });
}

void Shell::checkForUpdates() {
  manualCheck_ = true;
  updates_->check();
}

bool Shell::agentsRunning() {
  for (auto* m : context_.agentManagers()) {
    if (m->activeAgents() > 0) {
      return true;
    }
  }
  return false;
}

void Shell::showUpdate() {
  const auto& offer = updates_->offer();
  if (!offer) {
    return;
  }
  auto* dialog =
      new ui::UpdateDialog(QString::fromStdString(offer->version.toString()), QString::fromStdString(offer->notes),
                           offer->required, offer->notifyOnly, window_.get());
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  auto* updates = updates_.get();
  connect(dialog, &ui::UpdateDialog::downloadRequested, updates, &UpdateManager::download);
  connect(updates, &UpdateManager::downloadProgress, dialog, &ui::UpdateDialog::setProgress);
  connect(updates, &UpdateManager::downloadFinished, dialog, &ui::UpdateDialog::setDownloaded);
  connect(dialog, &ui::UpdateDialog::installRequested, this, [this, dialog] {
    const auto r = updates_->install(agentsRunning());
    dialog->setStatus(r.message);
    if (r.quitNow) {
      QApplication::quit();
    }
  });
  dialog->open();
}

void Shell::openOnboarding() {
  ui::GeneralForm general;
  general.language = QString::fromStdString(context_.config().get<std::string>("/general/language"));
  general.theme = ui::ThemeManager::toString(theme_->mode());
  auto* dialog = new ui::OnboardingDialog(providers_->forms(), general, window_.get());
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  connect(dialog, &QDialog::accepted, this, [this, dialog] {
    const auto r = dialog->result();
    (void)context_.config().set("/general/language", r.language.toStdString());
    theme_->setMode(ui::ThemeManager::modeFromString(r.theme));
    (void)context_.config().set("/appearance/theme", r.theme.toStdString());
    std::map<QString, QString> keys;
    if (!r.apiKey.isEmpty()) {
      keys[r.providerId] = r.apiKey;
    }
    providers_->apply(r.providerId, providers_->forms(), keys, QString::fromStdString(providers_->systemPrompt()));
  });
  connect(dialog, &QDialog::finished, this, [this] {
    // Skipped or finished: either way it does not come back.
    (void)context_.config().set("/general/onboarded", true);
    saveConfig();
  });
  dialog->open();
}

void Shell::applyProvider() {
  chat_->setProvider(providers_->activeProvider(), providers_->activeModel());
  chat_->setGenerationOptions({providers_->systemPrompt(), providers_->maxOutputTokens(), providers_->contextBudget()});
  window_->setModelLabel(providers_->label());
  mascot_.offline = providers_->activeProvider() == nullptr;
  updateMascot();
}

void Shell::openSettings() {
  auto* dialog = new ui::SettingsDialog(providers_->forms(),
                                        QString::fromStdString(context_.config().get<std::string>("/providers/active")),
                                        QString::fromStdString(providers_->systemPrompt()), window_.get());
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  connect(dialog, &ui::SettingsDialog::modelsRequested, this,
          [this, dialog](const QString& id, const QString& baseUrl, const QString& key) {
            providers_->listModels(id, baseUrl, key, dialog, [dialog, id](const QStringList& models, const QString& e) {
              dialog->setModels(id, models, e);
            });
          });
  ui::GeneralForm general;
  general.language = QString::fromStdString(context_.config().get<std::string>("/general/language"));
  general.theme = ui::ThemeManager::toString(theme_->mode());
  general.updateChannel = QString::fromStdString(context_.config().get<std::string>("/updates/channel"));
  general.autoCheckUpdates = context_.config().get<bool>("/updates/autoCheck");
  general.updatesConfigured = updates_->configured();
  dialog->setGeneral(general);
  connect(dialog, &ui::SettingsDialog::checkForUpdatesRequested, this, [this] { updates_->check(); });
  connect(updates_.get(), &UpdateManager::checkFinished, dialog,
          [dialog](bool, const QString& message) { dialog->setUpdateStatus(message); });
  connect(dialog, &QDialog::accepted, this, [this, dialog] {
    providers_->apply(dialog->activeProvider(), dialog->providers(), dialog->keyChanges(), dialog->systemPrompt());
    const auto g = dialog->general();
    theme_->setMode(ui::ThemeManager::modeFromString(g.theme));
    auto& config = context_.config();
    const bool updatesChanged = g.updateChannel.toStdString() != config.get<std::string>("/updates/channel");
    (void)config.set("/general/language", g.language.toStdString());
    (void)config.set("/appearance/theme", g.theme.toStdString());
    (void)config.set("/updates/channel", g.updateChannel.toStdString());
    (void)config.set("/updates/autoCheck", g.autoCheckUpdates);
    saveConfig();
    if (updatesChanged) {
      makeUpdater();
    }
  });
  dialog->open();
}

void Shell::persistConfig(const char* pointer, const QString& value) {
  if (!context_.config().set(pointer, value.toStdString()).empty()) {
    return;
  }
  saveConfig();
}

void Shell::saveConfig() {
  // Copy, then write on a pool thread: the GUI thread never does file I/O (spec 3.3.1).
  QThreadPool::globalInstance()->start([store = context_.config(), logger = context_.logger()] {
    try {
      store.save();
    } catch (const std::exception& e) {
      logger->error("config save failed: {}", e.what());
    }
  });
}

void Shell::wireMcp() {
  auto& mcp = context_.mcp();
  auto* panel = window_->mcpPanel();
  connect(&mcp, &McpManager::serversChanged, this, &Shell::refreshMcpServers);
  // The log can grow fast: redraw at most five times a second.
  auto* logTimer = new QTimer(this);
  logTimer->setSingleShot(true);
  logTimer->setInterval(200);
  connect(logTimer, &QTimer::timeout, this, &Shell::refreshMcpLog);
  connect(&mcp, &McpManager::logAppended, this, [logTimer, panel](const QString& server) {
    if (server == panel->logServer() && !logTimer->isActive()) {
      logTimer->start();
    }
  });
  connect(panel, &ui::McpPanel::logServerChanged, this, &Shell::refreshMcpLog);
  connect(panel, &ui::McpPanel::reconnectRequested, this,
          [this](const QString& s) { context_.mcp().reconnect(s.toStdString()); });
  connect(panel, &ui::McpPanel::disconnectRequested, this,
          [this](const QString& s) { context_.mcp().disconnect(s.toStdString()); });
  connect(panel, &ui::McpPanel::approveRequested, this,
          [this](const QString& s) { context_.mcp().approveChanges(s.toStdString()); });
  connect(panel, &ui::McpPanel::addRequested, this, [this](const ui::McpServerDraft& d) {
    auto servers = context_.config().effective()["mcp"].value("servers", nlohmann::json::array());
    nlohmann::json e = {{"name", d.name.toStdString()},
                        {"transport", d.transport.toStdString()},
                        {"trusted", d.trusted},
                        {"enabled", true}};
    if (d.transport == QLatin1String("stdio")) {
      e["command"] = d.command.toStdString();
      e["args"] = nlohmann::json::array();
      for (const auto& a : d.args) {
        e["args"].push_back(a.toStdString());
      }
    } else {
      e["url"] = d.url.toStdString();
    }
    for (auto it = servers.begin(); it != servers.end();) {
      it = it->value("name", std::string()) == d.name.toStdString() ? servers.erase(it) : it + 1;
    }
    servers.push_back(std::move(e));
    setMcpServers(servers);
  });
  connect(panel, &ui::McpPanel::removeRequested, this, [this](const QString& name) {
    auto servers = context_.config().effective()["mcp"].value("servers", nlohmann::json::array());
    for (auto it = servers.begin(); it != servers.end();) {
      it = it->value("name", std::string()) == name.toStdString() ? servers.erase(it) : it + 1;
    }
    setMcpServers(servers);
  });
  connect(panel, &ui::McpPanel::importRequested, this, [this](const QString& file) {
    // Read on a pool thread, merge on the GUI thread.
    auto inbox = core::util::Inbox::of(this);
    QThreadPool::globalInstance()->start([file, inbox, self = this] {
      QFile f(file);
      const QByteArray bytes = f.open(QIODevice::ReadOnly) ? f.read(4 * 1024 * 1024) : QByteArray();
      inbox.post([self, bytes] {
        const auto doc = nlohmann::json::parse(bytes.toStdString(), nullptr, false);
        std::vector<std::string> problems;
        const auto imported = McpManager::importClaudeDesktop(doc, problems);
        auto servers = self->context_.config().effective()["mcp"].value("servers", nlohmann::json::array());
        int added = 0;
        for (const auto& e : imported) {
          const bool exists = std::any_of(servers.begin(), servers.end(), [&](const nlohmann::json& s) {
            return s.value("name", std::string()) == e.value("name", std::string());
          });
          if (!exists) {
            servers.push_back(e);
            ++added;
          }
        }
        self->setMcpServers(servers);
        QString notice = tr("Imported %n MCP server(s), all untrusted.", nullptr, added);
        if (doc.is_discarded()) {
          notice = tr("Import failed: the file is not valid JSON.");
        } else if (!problems.empty()) {
          notice += QLatin1Char(' ') + QString::fromStdString(problems.front());
        }
        self->window_->showNotice(notice);
      });
    });
  });
  context_.startMcp();
  refreshMcpServers();
}

void Shell::setMcpServers(const nlohmann::json& servers) {
  const auto errors = context_.config().set("/mcp/servers", servers);
  if (!errors.empty()) {
    window_->showNotice(tr("MCP server not saved: %1").arg(QString::fromStdString(errors.front())));
    return;
  }
  saveConfig();
  // shortcut: reconnects every server after a change; fine for a handful, diff the list if users have many.
  context_.startMcp();
}

void Shell::refreshMcpServers() {
  QList<ui::McpServerRow> rows;
  for (const auto& v : context_.mcp().servers()) {
    ui::McpServerRow r;
    r.name = QString::fromStdString(v.config.name);
    r.transport = QString::fromStdString(v.config.transport);
    r.state = QString::fromUtf8(core::mcp::toString(v.state).data(),
                                static_cast<qsizetype>(core::mcp::toString(v.state).size()));
    r.error = QString::fromStdString(v.error);
    r.command = QString::fromStdString(v.command);
    r.trusted = v.config.trusted;
    r.enabled = v.config.enabled;
    r.tools = v.tools;
    r.resources = v.resources;
    r.prompts = v.prompts;
    for (const auto& t : v.changedTools) {
      r.changedTools << QString::fromStdString(t);
    }
    rows << r;
  }
  window_->mcpPanel()->setServers(rows);
  window_->setMcpStatus(context_.mcp().connectedCount(), context_.mcp().serverCount());
}

void Shell::refreshMcpLog() {
  const auto server = window_->mcpPanel()->logServer();
  QList<ui::McpLogRow> rows;
  for (const auto& e : context_.mcp().log(server.toStdString())) {
    rows << ui::McpLogRow{e.timeMs,
                          e.outgoing,
                          QString::fromStdString(e.kind),
                          QString::fromStdString(e.method),
                          QString::fromStdString(e.text),
                          e.latencyMs};
  }
  window_->mcpPanel()->setLog(server, rows);
}

namespace {

ui::SkillPreview previewOf(const infra::skills::StagedSkill& s) {
  ui::SkillPreview p;
  const auto& m = s.check.skill.manifest;
  p.name = QString::fromStdString(m.name);
  p.version = QString::fromStdString(m.version);
  p.description = QString::fromStdString(m.description);
  p.author = QString::fromStdString(m.author);
  p.license = QString::fromStdString(m.license);
  QFile md(QString::fromStdU16String((s.dir / "SKILL.md").u16string()));
  if (md.open(QIODevice::ReadOnly)) {
    p.skillMd = QString::fromUtf8(md.read(256 * 1024));
  }
  for (const auto& f : s.check.files) {
    p.files.append({QString::fromStdString(f.path), QString::fromStdString(f.sha256)});
  }
  for (const auto& x : m.permissions) {
    p.permissions << QString::fromStdString(x.permission + (x.scope.empty() ? "" : " (" + x.scope + ")"));
  }
  for (const auto& r : m.runtimes) {
    p.runtimes << QString::fromStdString(r);
  }
  for (const auto& r : m.requires_) {
    p.requires_ << QString::fromStdString(r.name + (r.range.empty() ? "" : " " + r.range));
  }
  const auto& o = s.origin;
  p.origin = QString::fromStdString(o.kind + ": " + o.source + (o.commit.empty() ? "" : " @ " + o.commit));
  p.foreign = s.foreign;
  for (const auto& e : s.check.allErrors()) {
    p.errors << QString::fromStdString(e);
  }
  for (const auto& w : s.check.warnings) {
    p.warnings << QString::fromStdString(w);
  }
  for (const auto& c : s.conflicts) {
    p.conflicts << QString::fromStdString(c);
  }
  return p;
}

QList<ui::SkillRow> skillRows(const infra::skills::SkillStore& store) {
  QList<ui::SkillRow> rows;
  const auto problems = store.dependencyProblems();
  for (const auto& s : store.list()) {
    ui::SkillRow r;
    r.name = QString::fromStdString(s.name);
    r.description = QString::fromStdString(s.description);
    r.activeVersion = QString::fromStdString(s.activeVersion);
    for (const auto& [v, info] : s.versions) {
      r.versions << QString::fromStdString(v);
    }
    r.enabled = s.enabled;
    r.changed = s.changed;
    if (const auto it = s.versions.find(s.activeVersion); it != s.versions.end()) {
      r.foreign = it->second.foreign;
      r.origin = QString::fromStdString(it->second.origin.kind + ": " + it->second.origin.source);
    }
    for (const auto& p : problems) {
      if (p.rfind(s.name + " ", 0) == 0) {
        r.problem = QString::fromStdString(p);
      }
    }
    rows << r;
  }
  return rows;
}

}  // namespace

void Shell::openSkills() {
  auto* dialog = new ui::SkillsDialog(window_.get());
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  auto& store = context_.skills();
  dialog->setSkills(skillRows(store));
  // Store calls do file I/O: run them on the pool and come back to the dialog's thread.
  const auto offThread = [dialog](std::function<void()> work, std::function<void(QString)> done) {
    dialog->setBusy(Shell::tr("Working…"));
    auto inbox = core::util::Inbox::of(dialog);
    QThreadPool::globalInstance()->start([work = std::move(work), done = std::move(done), inbox] {
      QString error;
      try {
        work();
      } catch (const std::exception& e) {
        error = QString::fromStdString(e.what());
      }
      inbox.post([done, error] { done(error); });
    });
  };
  const auto refresh = [dialog, &store](const QString& error) {
    dialog->setBusy(error);
    dialog->setSkills(skillRows(store));
  };
  const auto preview = [dialog, &store, offThread, refresh](std::shared_ptr<infra::skills::StagedSkill> staged) {
    auto* p = new ui::SkillPreviewDialog(previewOf(*staged), dialog);
    p->setAttribute(Qt::WA_DeleteOnClose);
    QObject::connect(p, &QDialog::accepted, dialog, [&store, staged, offThread, refresh] {
      offThread(
          [&store, staged] {
            store.install(*staged);
            store.discard(*staged);
          },
          refresh);
    });
    QObject::connect(p, &QDialog::rejected, dialog, [&store, staged, offThread, refresh] {
      offThread([&store, staged] { store.discard(*staged); }, refresh);
    });
    p->open();
  };
  const auto stage = [offThread, preview, dialog](std::function<infra::skills::StagedSkill()> fn) {
    auto staged = std::make_shared<infra::skills::StagedSkill>();
    offThread([fn = std::move(fn), staged] { *staged = fn(); },
              [staged, preview, dialog](const QString& error) {
                dialog->setBusy(error);
                if (error.isEmpty()) {
                  preview(staged);
                }
              });
  };
  connect(dialog, &ui::SkillsDialog::importFolderRequested, dialog, [&store, stage](const QString& folder) {
    stage([&store, folder] { return store.stageFolder(std::filesystem::path(folder.toStdU16String())); });
  });
  connect(dialog, &ui::SkillsDialog::importZipRequested, dialog, [&store, stage](const QString& file) {
    stage([&store, file] { return store.stageZip(std::filesystem::path(file.toStdU16String())); });
  });
  connect(dialog, &ui::SkillsDialog::importGitRequested, dialog,
          [&store, stage](const QString& url, const QString& ref) {
            stage([&store, url, ref] { return store.stageGit(url.toStdString(), ref.toStdString()); });
          });
  connect(dialog, &ui::SkillsDialog::enabledChanged, dialog, [&store, offThread, refresh](const QString& n, bool on) {
    offThread([&store, n, on] { store.setEnabled(n.toStdString(), on); }, refresh);
  });
  connect(dialog, &ui::SkillsDialog::versionChosen, dialog,
          [&store, offThread, refresh](const QString& n, const QString& v) {
            offThread([&store, n, v] { store.setActiveVersion(n.toStdString(), v.toStdString()); }, refresh);
          });
  connect(dialog, &ui::SkillsDialog::removeRequested, dialog, [&store, offThread, refresh](const QString& n) {
    offThread([&store, n] { store.remove(n.toStdString()); }, refresh);
  });
  connect(dialog, &ui::SkillsDialog::approveRequested, dialog, [&store, offThread, refresh](const QString& n) {
    offThread([&store, n] { store.approveChanges(n.toStdString()); }, refresh);
  });
  dialog->open();
}

}  // namespace od::app
