#include "ProviderService.hpp"

#include <QThreadPool>

#include "od/core/config/SecretStore.hpp"
#include "od/core/util/Inbox.hpp"
#include "od/infra/providers/HttpModelProvider.hpp"

#include "AppContext.hpp"

namespace od::app {

namespace {

const char* const kHttpProviders[] = {"anthropic", "openai", "ollama"};

std::string keyName(const std::string& id) {
  return core::config::secretKey("provider", id, "api_key");
}

}  // namespace

ProviderService::ProviderService(AppContext& context, QObject* parent) : QObject(parent), context_(context) {}

void ProviderService::loadKeys() {
  // Keychain callbacks arrive on its worker thread; the inbox runs them here, and only while this lives.
  const auto inbox = core::util::Inbox::of(this);
  for (const char* id : kHttpProviders) {
    context_.secrets().read(
        keyName(id), [this, inbox, id = std::string(id)](std::optional<std::string> value, std::string error) {
          inbox.post([this, id, value = std::move(value), error = std::move(error)] {
            if (!error.empty()) {
              context_.logger()->warn("keychain read for provider {} failed: {}", id, error);
              return;
            }
            auto* p = dynamic_cast<infra::providers::HttpModelProvider*>(context_.providers().find(id));
            if (p != nullptr && value) {
              p->setApiKey(*value);
              hasKey_[id] = true;
              emit changed();
            }
          });
        });
  }
}

core::providers::IModelProvider* ProviderService::activeProvider() const {
  return context_.providers().find(context_.config().get<std::string>("/providers/active"));
}

std::string ProviderService::activeModel() const {
  const std::string id = context_.config().get<std::string>("/providers/active");
  if (id == "mock") {
    return "mock-1";
  }
  return context_.config().effective()["providers"][id].value("model", "");
}

QString ProviderService::label() const {
  const auto* p = activeProvider();
  if (p == nullptr) {
    return tr("No model connected");
  }
  const std::string model = activeModel();
  return QString::fromStdString(p->displayName()) +
         (model.empty() ? tr(" · no model selected") : QStringLiteral(" · ") + QString::fromStdString(model));
}

std::string ProviderService::systemPrompt() const {
  return context_.config().get<std::string>("/providers/systemPrompt");
}

int ProviderService::maxOutputTokens() const {
  return context_.config().get<int>("/providers/maxOutputTokens");
}

std::size_t ProviderService::contextBudget() const {
  return context_.config().get<std::size_t>("/providers/contextBudgetTokens");
}

std::vector<ui::ProviderForm> ProviderService::forms() const {
  std::vector<ui::ProviderForm> out;
  const auto& cfg = context_.config().effective()["providers"];
  for (const char* id : kHttpProviders) {
    const auto* p = context_.providers().find(id);
    if (p == nullptr) {
      continue;
    }
    const auto it = hasKey_.find(id);
    out.push_back({QString::fromLatin1(id), QString::fromStdString(p->displayName()),
                   QString::fromStdString(cfg[id].value("baseUrl", "")),
                   QString::fromStdString(cfg[id].value("model", "")), true, it != hasKey_.end() && it->second});
  }
  out.push_back({QStringLiteral("mock"), tr("Mock (offline demo)"), {}, {}, false, false});
  return out;
}

void ProviderService::setConfig(const std::string& pointer, nlohmann::json value) {
  for (const auto& e : context_.config().set(pointer, std::move(value))) {
    emit problem(QString::fromStdString(e));
  }
}

void ProviderService::saveConfig() {
  // Copy, then write on a pool thread: the GUI thread never does file I/O (spec 3.3.1).
  QThreadPool::globalInstance()->start([store = context_.config(), logger = context_.logger()] {
    try {
      store.save();
    } catch (const std::exception& e) {
      logger->error("config save failed: {}", e.what());
    }
  });
}

void ProviderService::apply(const QString& activeId, const std::vector<ui::ProviderForm>& forms,
                            const std::map<QString, QString>& keyChanges, const QString& systemPrompt) {
  setConfig("/providers/active", activeId.toStdString());
  setConfig("/providers/systemPrompt", systemPrompt.toStdString());
  for (const auto& f : forms) {
    if (!f.usesEndpoint) {
      continue;
    }
    const std::string id = f.id.toStdString();
    setConfig("/providers/" + id + "/baseUrl", f.baseUrl.toStdString());
    setConfig("/providers/" + id + "/model", f.model.toStdString());
    if (auto* p = dynamic_cast<infra::providers::HttpModelProvider*>(context_.providers().find(id))) {
      auto s = p->settings();
      s.baseUrl = f.baseUrl.toStdString();
      s.model = f.model.toStdString();
      p->setSettings(std::move(s));
    }
  }
  saveConfig();

  for (const auto& [qid, key] : keyChanges) {
    const std::string id = qid.toStdString();
    auto* p = dynamic_cast<infra::providers::HttpModelProvider*>(context_.providers().find(id));
    if (p == nullptr) {
      continue;
    }
    p->setApiKey(key.toStdString());
    hasKey_[id] = !key.isEmpty();
    auto done = [this, inbox = core::util::Inbox::of(this), id](std::string error) {
      if (!error.empty()) {
        inbox.post([this, id, error] {
          emit problem(tr("Keychain error for %1: %2").arg(QString::fromStdString(id), QString::fromStdString(error)));
        });
      }
    };
    if (key.isEmpty()) {
      context_.secrets().remove(keyName(id), done);
    } else {
      context_.secrets().write(keyName(id), key.toStdString(), done);
    }
  }
  emit changed();
}

void ProviderService::listModels(const QString& providerId, const QString& baseUrl, const QString& typedKey,
                                 QObject* context, std::function<void(QStringList, QString)> done) {
  auto* p = dynamic_cast<infra::providers::HttpModelProvider*>(context_.providers().find(providerId.toStdString()));
  if (p == nullptr) {
    done({}, tr("unknown provider"));
    return;
  }
  auto probe = p->settings();
  probe.baseUrl = baseUrl.toStdString();
  p->listModelsWith(probe, typedKey.isEmpty() ? std::nullopt : std::optional<std::string>(typedKey.toStdString()),
                    context,
                    [done = std::move(done)](std::vector<core::providers::ModelInfo> models, std::string error) {
                      QStringList names;
                      for (const auto& m : models) {
                        names << QString::fromStdString(m.id);
                      }
                      done(names, QString::fromStdString(error));
                    });
}

}  // namespace od::app
