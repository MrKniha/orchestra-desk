#include "Shell.hpp"

#include <QSettings>
#include <QSplitter>
#include <QThreadPool>

#include "od/ui/MainWindow.hpp"
#include "od/ui/Sidebar.hpp"
#include "od/ui/chat/ChatView.hpp"
#include "od/ui/chat/Composer.hpp"
#include "od/ui/mascot/Mascot.hpp"
#include "od/ui/theme/Theme.hpp"

#include "AppContext.hpp"
#include "ChatController.hpp"

namespace od::app {

Shell::Shell(AppContext& context, QObject* parent)
    : QObject(parent),
      context_(context),
      theme_(std::make_unique<ui::ThemeManager>()),
      chat_(std::make_unique<ChatController>(context.dbWriter(), context.dbReader(), context.eventBus(),
                                             context.clock(), context.ids())),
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
  connect(&w, &ui::MainWindow::killSwitchRequested, this,
          [this] { context_.logger()->warn("kill switch pressed (no agents yet, M4)"); });

  // Splitter widths survive restarts (spec 5.1).
  QSettings settings;
  w.splitter()->restoreState(settings.value(QStringLiteral("ui/splitter")).toByteArray());
  connect(w.splitter(), &QSplitter::splitterMoved, this,
          [this] { QSettings().setValue(QStringLiteral("ui/splitter"), window_->splitter()->saveState()); });

  c.loadConversations();
}

Shell::~Shell() = default;

void Shell::show() {
  window_->show();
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
