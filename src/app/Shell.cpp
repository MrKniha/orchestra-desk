#include "Shell.hpp"

#include <QSettings>
#include <QSplitter>
#include <QThreadPool>

#include "od/core/providers/Provider.hpp"
#include "od/ui/MainWindow.hpp"
#include "od/ui/SettingsDialog.hpp"
#include "od/ui/Sidebar.hpp"
#include "od/ui/activity/ActivityPanel.hpp"
#include "od/ui/chat/ChatView.hpp"
#include "od/ui/chat/Composer.hpp"
#include "od/ui/mascot/Mascot.hpp"
#include "od/ui/permissions/PermissionDialog.hpp"
#include "od/ui/theme/Theme.hpp"

#include "ActivityModel.hpp"
#include "AppContext.hpp"
#include "ChatController.hpp"
#include "ProviderService.hpp"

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
    window_->sidebar()->mascot()->animator().setState(typing ? ui::MascotState::Listening : ui::MascotState::Idle);
  });
  connect(&c, &ChatController::storageError, this,
          [this](const QString& e) { context_.logger()->error("storage: {}", e.toStdString()); });
  // Model answers (M3).
  connect(providers_.get(), &ProviderService::changed, this, &Shell::applyProvider);
  connect(providers_.get(), &ProviderService::problem, this, [this](const QString& m) { window_->showNotice(m); });
  connect(w.composer(), &ui::Composer::stopRequested, &c, &ChatController::stopGeneration);
  connect(&c, &ChatController::generatingChanged, this, [this](bool generating) {
    window_->composer()->setGenerating(generating);
    window_->setAssistantState(generating ? ui::MascotState::Thinking : ui::MascotState::Idle);
  });
  connect(&c, &ChatController::firstTokenReceived, this,
          [this] { window_->setAssistantState(ui::MascotState::Working); });
  connect(&c, &ChatController::generationError, this, [this](const QString& message) {
    window_->showNotice(message, 15000);
    window_->setAssistantState(ui::MascotState::Error);
  });
  connect(&c, &ChatController::contextTruncated, this, [this](int dropped) {
    window_->showNotice(tr("Context truncated: %n older message(s) were not sent to the model.", nullptr, dropped));
  });
  connect(&w, &ui::MainWindow::settingsRequested, this, &Shell::openSettings);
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
  connect(&c, &ChatController::toolStarted, this, [this] { window_->setAssistantState(ui::MascotState::Working); });
  applyProvider();
  providers_->loadKeys();

  // Splitter widths survive restarts (spec 5.1).
  QSettings settings;
  w.splitter()->restoreState(settings.value(QStringLiteral("ui/splitter")).toByteArray());
  connect(w.splitter(), &QSplitter::splitterMoved, this,
          [this] { QSettings().setValue(QStringLiteral("ui/splitter"), window_->splitter()->saveState()); });

  c.loadConversations();
}

Shell::~Shell() {
  chat_->stopGeneration();
  context_.toolExecutor().setPrompter(nullptr);  // the prompter dies with the window
}

void Shell::show() {
  window_->show();
}

void Shell::applyProvider() {
  chat_->setProvider(providers_->activeProvider(), providers_->activeModel());
  chat_->setGenerationOptions({providers_->systemPrompt(), providers_->maxOutputTokens(), providers_->contextBudget()});
  window_->setModelLabel(providers_->label());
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
  connect(dialog, &QDialog::accepted, this, [this, dialog] {
    providers_->apply(dialog->activeProvider(), dialog->providers(), dialog->keyChanges(), dialog->systemPrompt());
  });
  dialog->open();
}

void Shell::persistConfig(const char* pointer, const QString& value) {
  if (!context_.config().set(pointer, value.toStdString()).empty()) {
    return;
  }
  // Copy, then write on a pool thread: the GUI thread never does file I/O (spec 3.3.1).
  QThreadPool::globalInstance()->start([store = context_.config(), logger = context_.logger()] {
    try {
      store.save();
    } catch (const std::exception& e) {
      logger->error("config save failed: {}", e.what());
    }
  });
}

}  // namespace od::app
