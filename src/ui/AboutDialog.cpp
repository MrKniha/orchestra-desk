#include "od/ui/AboutDialog.hpp"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QStackedWidget>
#include <QTextBrowser>
#include <QVBoxLayout>

#include "od/core/BuildInfo.hpp"
#include "od/ui/mascot/Mascot.hpp"

namespace od::ui {

namespace {

QString qs(std::string_view s) {
  return QString::fromUtf8(s.data(), static_cast<qsizetype>(s.size()));
}

QLabel* wrapped(const QString& text, QWidget* parent) {
  auto* l = new QLabel(text, parent);
  l->setWordWrap(true);
  return l;
}

void fill(QComboBox* box, const std::vector<std::pair<QString, QString>>& items, const QString& value) {
  for (const auto& [label, data] : items) {
    box->addItem(label, data);
  }
  const int i = box->findData(value);
  box->setCurrentIndex(i < 0 ? 0 : i);
}

}  // namespace

AboutWidget::AboutWidget(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("AboutWidget"));
  auto* layout = new QVBoxLayout(this);
  auto* mascot = new MascotWidget(128, this);
  mascot->setObjectName(QStringLiteral("AboutMascot"));
  layout->addWidget(mascot, 0, Qt::AlignHCenter);
  auto* name = new QLabel(QStringLiteral("<h2>%1</h2>").arg(qs(core::build::kAppName).toHtmlEscaped()), this);
  name->setAlignment(Qt::AlignHCenter);
  layout->addWidget(name);
  auto* version = new QLabel(tr("Version %1").arg(versionText()), this);
  version->setObjectName(QStringLiteral("AboutVersion"));
  version->setAlignment(Qt::AlignHCenter);
  version->setTextInteractionFlags(Qt::TextSelectableByMouse);
  layout->addWidget(version);
  auto* text = wrapped(tr("A native desktop assistant for chats, projects and teams of AI agents. "
                          "Every action is shown in the Activity Timeline and needs your permission. "
                          "The mascot's name is %1.")
                           .arg(qs(core::build::kMascotName)),
                       this);
  text->setAlignment(Qt::AlignHCenter);
  layout->addWidget(text);
  layout->addStretch(1);
}

QString AboutWidget::versionText() {
  return QStringLiteral("%1 (%2), Qt %3").arg(qs(core::build::kVersion), qs(core::build::kGitHash), qs(qVersion()));
}

OnboardingDialog::OnboardingDialog(std::vector<ProviderForm> providers, const GeneralForm& general, QWidget* parent)
    : QDialog(parent),
      providers_(std::move(providers)),
      pages_(new QStackedWidget(this)),
      language_(new QComboBox(this)),
      theme_(new QComboBox(this)),
      provider_(new QComboBox(this)),
      key_(new QLineEdit(this)),
      keyNote_(nullptr),
      back_(new QPushButton(tr("Back"), this)),
      next_(new QPushButton(tr("Next"), this)) {
  setObjectName(QStringLiteral("OnboardingDialog"));
  setWindowTitle(tr("Welcome to Orchestra Desk"));
  resize(560, 460);

  // 1. Welcome and language.
  auto* welcome = new QWidget(pages_);
  auto* wl = new QVBoxLayout(welcome);
  auto* mascot = new MascotWidget(128, welcome);
  mascot->setObjectName(QStringLiteral("OnboardingMascot"));
  wl->addWidget(mascot, 0, Qt::AlignHCenter);
  wl->addWidget(wrapped(tr("<h2>Hi, I am %1.</h2>").arg(qs(core::build::kMascotName)), welcome));
  wl->addWidget(wrapped(tr("Orchestra Desk is a desktop assistant for chats, projects and teams of AI agents. "
                           "A few choices and you can start."),
                        welcome));
  auto* lf = new QFormLayout;
  fill(language_,
       {{QStringLiteral("Slovenčina"), QStringLiteral("sk")}, {QStringLiteral("English"), QStringLiteral("en")}},
       general.language);
  language_->setAccessibleName(tr("Language"));
  language_->setObjectName(QStringLiteral("OnboardingLanguage"));
  lf->addRow(tr("Language:"), language_);
  wl->addLayout(lf);
  wl->addWidget(wrapped(tr("A new language is used after a restart."), welcome));
  wl->addStretch(1);
  pages_->addWidget(welcome);

  // 2. Appearance.
  auto* look = new QWidget(pages_);
  auto* ll = new QVBoxLayout(look);
  ll->addWidget(wrapped(tr("<h3>Appearance</h3>"), look));
  auto* tf = new QFormLayout;
  fill(theme_,
       {{tr("Follow the system"), QStringLiteral("system")},
        {tr("Light"), QStringLiteral("light")},
        {tr("Dark"), QStringLiteral("dark")}},
       general.theme);
  theme_->setAccessibleName(tr("Theme"));
  theme_->setObjectName(QStringLiteral("OnboardingTheme"));
  tf->addRow(tr("Theme:"), theme_);
  ll->addLayout(tf);
  ll->addStretch(1);
  pages_->addWidget(look);

  // 3. Model provider.
  auto* model = new QWidget(pages_);
  auto* ml = new QVBoxLayout(model);
  ml->addWidget(wrapped(tr("<h3>Model provider</h3>"), model));
  ml->addWidget(wrapped(tr("Choose who answers. The offline demo needs no account; you can change this later "
                           "in Settings."),
                        model));
  auto* pf = new QFormLayout;
  for (const auto& p : providers_) {
    provider_->addItem(p.name, p.id);
  }
  provider_->setAccessibleName(tr("Model provider"));
  provider_->setObjectName(QStringLiteral("OnboardingProvider"));
  pf->addRow(tr("Provider:"), provider_);
  key_->setEchoMode(QLineEdit::Password);
  key_->setAccessibleName(tr("API key"));
  pf->addRow(tr("API key:"), key_);
  ml->addLayout(pf);
  keyNote_ = wrapped(QString(), model);
  ml->addWidget(keyNote_);
  ml->addStretch(1);
  pages_->addWidget(model);
  auto updateKey = [this] {
    const auto i = static_cast<std::size_t>(std::max(0, provider_->currentIndex()));
    const bool usesKey = i < providers_.size() && providers_[i].usesEndpoint;
    key_->setEnabled(usesKey);
    keyNote_->setText(!usesKey ? tr("The offline demo streams scripted answers.")
                      : providers_[i].hasKey
                          ? tr("A key is already stored in the system keychain. Leave the field empty to keep it.")
                          : tr("The key goes to the operating system keychain only, never to files or logs. "
                               "Local servers such as Ollama need none."));
  };
  connect(provider_, &QComboBox::currentIndexChanged, this, updateKey);
  updateKey();

  // 4. Safety basics.
  auto* safety = new QWidget(pages_);
  auto* sl = new QVBoxLayout(safety);
  sl->addWidget(wrapped(tr("<h3>You stay in control</h3>"), safety));
  sl->addWidget(wrapped(tr("<ul><li>Every file change, program run and network request asks for your permission "
                           "first.</li>"
                           "<li>The Activity Timeline on the right shows everything that happened.</li>"
                           "<li>The kill switch (Ctrl+Shift+K) stops all requests, tools and agents at once.</li>"
                           "<li>If something goes wrong, start with <code>--safe-mode</code>: no MCP servers and "
                           "no skills.</li></ul>"),
                        safety));
  sl->addStretch(1);
  pages_->addWidget(safety);

  auto* skip = new QPushButton(tr("Skip"), this);
  connect(skip, &QPushButton::clicked, this, &QDialog::reject);
  connect(back_, &QPushButton::clicked, this, &OnboardingDialog::back);
  connect(next_, &QPushButton::clicked, this, &OnboardingDialog::next);
  auto* buttons = new QHBoxLayout;
  buttons->addWidget(skip);
  buttons->addStretch(1);
  buttons->addWidget(back_);
  buttons->addWidget(next_);
  next_->setDefault(true);

  auto* layout = new QVBoxLayout(this);
  layout->addWidget(pages_, 1);
  layout->addLayout(buttons);
  updateButtons();
}

int OnboardingDialog::page() const {
  return pages_->currentIndex();
}

int OnboardingDialog::pageCount() const {
  return pages_->count();
}

void OnboardingDialog::next() {
  if (page() + 1 >= pageCount()) {
    accept();
    return;
  }
  pages_->setCurrentIndex(page() + 1);
  updateButtons();
}

void OnboardingDialog::back() {
  pages_->setCurrentIndex(std::max(0, page() - 1));
  updateButtons();
}

void OnboardingDialog::updateButtons() {
  back_->setEnabled(page() > 0);
  next_->setText(page() + 1 >= pageCount() ? tr("Start") : tr("Next"));
}

OnboardingDialog::Result OnboardingDialog::result() const {
  Result r;
  r.language = language_->currentData().toString();
  r.theme = theme_->currentData().toString();
  r.providerId = provider_->currentData().toString();
  r.apiKey = key_->isEnabled() ? key_->text() : QString();
  return r;
}

UpdateDialog::UpdateDialog(const QString& version, const QString& notes, bool required, bool notifyOnly,
                           QWidget* parent)
    : QDialog(parent),
      status_(new QLabel(this)),
      progress_(new QProgressBar(this)),
      download_(new QPushButton(tr("Download"), this)),
      install_(new QPushButton(tr("Install"), this)) {
  setObjectName(QStringLiteral("UpdateDialog"));
  setWindowTitle(tr("Update available"));
  resize(480, 360);
  auto* layout = new QVBoxLayout(this);
  layout->addWidget(wrapped(tr("<h3>Orchestra Desk %1 is available</h3>").arg(version.toHtmlEscaped()), this));
  if (required) {
    layout->addWidget(wrapped(tr("This version is no longer supported. Please update."), this));
  }
  auto* notesView = new QTextBrowser(this);
  notesView->setPlainText(notes);  // plain text: release notes never run as HTML
  notesView->setAccessibleName(tr("Release notes"));
  layout->addWidget(notesView, 1);
  progress_->setVisible(false);
  layout->addWidget(progress_);
  status_->setWordWrap(true);
  status_->setObjectName(QStringLiteral("UpdateDialogStatus"));
  layout->addWidget(status_);
  auto* box = new QDialogButtonBox(this);
  auto* later = box->addButton(tr("Later"), QDialogButtonBox::RejectRole);
  connect(later, &QPushButton::clicked, this, &QDialog::reject);
  if (notifyOnly) {
    status_->setText(tr("Install it with your system package manager (for example apt)."));
    download_->setVisible(false);
    install_->setVisible(false);
  } else {
    box->addButton(download_, QDialogButtonBox::ActionRole);
    box->addButton(install_, QDialogButtonBox::AcceptRole);
    install_->setEnabled(false);
    connect(download_, &QPushButton::clicked, this, [this] {
      download_->setEnabled(false);
      progress_->setVisible(true);
      progress_->setRange(0, 0);
      status_->setText(tr("Downloading…"));
      emit downloadRequested();
    });
    connect(install_, &QPushButton::clicked, this, &UpdateDialog::installRequested);
  }
  layout->addWidget(box);
}

void UpdateDialog::setProgress(qint64 received, qint64 total) {
  if (total > 0) {
    progress_->setRange(0, 1000);
    progress_->setValue(static_cast<int>(received * 1000 / total));
  }
}

void UpdateDialog::setDownloaded(const QString& error) {
  progress_->setVisible(false);
  if (!error.isEmpty()) {
    download_->setEnabled(true);
    status_->setText(tr("Download failed: %1").arg(error));
    return;
  }
  install_->setEnabled(true);
  install_->setDefault(true);
  status_->setText(tr("Downloaded and verified. Ready to install."));
}

void UpdateDialog::setStatus(const QString& text) {
  status_->setText(text);
}

}  // namespace od::ui
