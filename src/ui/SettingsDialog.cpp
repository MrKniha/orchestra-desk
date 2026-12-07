#include "od/ui/SettingsDialog.hpp"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStackedWidget>
#include <QTabWidget>
#include <QUrl>
#include <QVBoxLayout>

namespace od::ui {

SettingsDialog::SettingsDialog(std::vector<ProviderForm> providers, const QString& activeId,
                               const QString& systemPrompt, QWidget* parent)
    : QDialog(parent),
      active_(new QComboBox(this)),
      stack_(new QStackedWidget(this)),
      systemPrompt_(new QPlainTextEdit(this)) {
  setWindowTitle(tr("Settings"));
  setObjectName(QStringLiteral("SettingsDialog"));
  resize(620, 460);

  auto* tabs = new QTabWidget(this);

  // Providers tab.
  auto* providersTab = new QWidget(tabs);
  auto* pv = new QVBoxLayout(providersTab);
  auto* activeRow = new QFormLayout;
  active_->setAccessibleName(tr("Active provider"));
  activeRow->addRow(tr("Active provider:"), active_);
  pv->addLayout(activeRow);
  pv->addWidget(stack_, 1);

  for (auto& form : providers) {
    Page page;
    page.form = form;
    auto* w = new QWidget(stack_);
    auto* f = new QFormLayout(w);
    if (form.usesEndpoint) {
      page.baseUrl = new QLineEdit(form.baseUrl, w);
      page.baseUrl->setAccessibleName(tr("%1 base URL").arg(form.name));
      f->addRow(tr("Base URL:"), page.baseUrl);

      page.model = new QComboBox(w);
      page.model->setEditable(true);
      page.model->setEditText(form.model);
      page.model->setAccessibleName(tr("%1 model").arg(form.name));
      page.load = new QPushButton(tr("Load models"), w);
      auto* modelRow = new QHBoxLayout;
      modelRow->addWidget(page.model, 1);
      modelRow->addWidget(page.load);
      f->addRow(tr("Model:"), modelRow);

      page.key = new QLineEdit(w);
      page.key->setEchoMode(QLineEdit::Password);
      page.key->setAccessibleName(tr("%1 API key").arg(form.name));
      page.key->setPlaceholderText(form.hasKey ? tr("Stored in the system keychain") : tr("Not set"));
      page.forget = new QPushButton(tr("Forget key"), w);
      page.forget->setEnabled(form.hasKey);
      auto* keyRow = new QHBoxLayout;
      keyRow->addWidget(page.key, 1);
      keyRow->addWidget(page.forget);
      f->addRow(tr("API key:"), keyRow);

      auto* note = new QLabel(tr("API keys are stored only in the operating system keychain, never in config "
                                 "files or logs."),
                              w);
      note->setWordWrap(true);
      f->addRow(note);
    } else {
      auto* info = new QLabel(tr("Offline demo provider. It streams scripted answers and needs no network. "
                                 "A scenario file can be set as providers.mock.scenario in config.json."),
                              w);
      info->setWordWrap(true);
      f->addRow(info);
    }
    page.status = new QLabel(w);
    page.status->setWordWrap(true);
    page.status->setAccessibleName(tr("Status"));
    f->addRow(page.status);
    stack_->addWidget(w);
    active_->addItem(form.name, form.id);
    pages_.push_back(page);
  }

  for (std::size_t i = 0; i < pages_.size(); ++i) {
    Page& page = pages_[i];
    if (page.load != nullptr) {
      connect(page.load, &QPushButton::clicked, this, [this, i] {
        Page& p = pages_[i];
        p.status->setText(tr("Loading models…"));
        p.load->setEnabled(false);
        emit modelsRequested(p.form.id, p.baseUrl->text().trimmed(), p.key->text());
      });
      connect(page.forget, &QPushButton::clicked, this, [this, i] {
        Page& p = pages_[i];
        keyChanges_[p.form.id] = QString();
        p.key->clear();
        p.key->setPlaceholderText(tr("Will be removed on OK"));
        p.forget->setEnabled(false);
      });
      connect(page.key, &QLineEdit::textEdited, this, [this, i](const QString& text) {
        Page& p = pages_[i];
        if (text.isEmpty()) {
          keyChanges_.erase(p.form.id);
        } else {
          keyChanges_[p.form.id] = text;
        }
      });
      connect(page.baseUrl, &QLineEdit::textChanged, this, &SettingsDialog::validate);
    }
  }
  connect(active_, &QComboBox::currentIndexChanged, stack_, &QStackedWidget::setCurrentIndex);
  const int activeIndex = active_->findData(activeId);
  active_->setCurrentIndex(activeIndex < 0 ? 0 : activeIndex);
  stack_->setCurrentIndex(active_->currentIndex());
  tabs->addTab(providersTab, tr("Model providers"));

  // Chat tab.
  auto* chatTab = new QWidget(tabs);
  auto* cv = new QVBoxLayout(chatTab);
  auto* label = new QLabel(tr("System prompt for new answers:"), chatTab);
  label->setBuddy(systemPrompt_);
  systemPrompt_->setPlainText(systemPrompt);
  systemPrompt_->setAccessibleName(tr("System prompt"));
  cv->addWidget(label);
  cv->addWidget(systemPrompt_, 1);
  tabs->addTab(chatTab, tr("Chat"));

  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
  ok_ = buttons->button(QDialogButtonBox::Ok);
  connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

  auto* layout = new QVBoxLayout(this);
  layout->addWidget(tabs, 1);
  layout->addWidget(buttons);
  validate();
}

bool SettingsDialog::isSafeEndpoint(const QString& text) {
  const QUrl url(text.trimmed());
  if (!url.isValid() || url.host().isEmpty()) {
    return false;
  }
  const QString scheme = url.scheme().toLower();
  if (scheme == QLatin1String("https")) {
    return true;
  }
  const QString host = url.host().toLower();
  return scheme == QLatin1String("http") &&
         (host == QLatin1String("localhost") || host.startsWith(QLatin1String("127.")) || host == QLatin1String("::1"));
}

void SettingsDialog::validate() {
  bool ok = true;
  for (auto& p : pages_) {
    if (p.baseUrl == nullptr) {
      continue;
    }
    const bool safe = isSafeEndpoint(p.baseUrl->text());
    p.status->setText(safe ? QString() : tr("The base URL must use https:// (plain http:// only for this computer)."));
    ok = ok && safe;
  }
  if (ok_ != nullptr) {
    ok_->setEnabled(ok);
  }
}

QString SettingsDialog::activeProvider() const {
  return active_->currentData().toString();
}

std::vector<ProviderForm> SettingsDialog::providers() const {
  std::vector<ProviderForm> out;
  for (const auto& p : pages_) {
    ProviderForm f = p.form;
    if (p.baseUrl != nullptr) {
      f.baseUrl = p.baseUrl->text().trimmed();
      f.model = p.model->currentText().trimmed();
    }
    out.push_back(f);
  }
  return out;
}

QString SettingsDialog::systemPrompt() const {
  return systemPrompt_->toPlainText();
}

void SettingsDialog::setModels(const QString& providerId, const QStringList& models, const QString& error) {
  for (auto& p : pages_) {
    if (p.form.id != providerId || p.model == nullptr) {
      continue;
    }
    p.load->setEnabled(true);
    if (!error.isEmpty()) {
      p.status->setText(tr("Could not load models: %1").arg(error));
      return;
    }
    const QString current = p.model->currentText();
    p.model->clear();
    p.model->addItems(models);
    p.model->setEditText(current.isEmpty() && !models.isEmpty() ? models.front() : current);
    p.status->setText(tr("%n model(s) available.", nullptr, static_cast<int>(models.size())));
  }
}

}  // namespace od::ui
