#pragma once

#include <memory>
#include <mutex>
#include <optional>
#include <string>

#include "od/core/providers/Provider.hpp"
#include "od/core/providers/Retry.hpp"
#include "od/infra/net/HttpClient.hpp"
#include "od/infra/providers/Adapters.hpp"

namespace od::infra::providers {

// IModelProvider over HTTP for any ProtocolAdapter: requests and decoding run on the network thread,
// events are delivered on the caller's thread (ADR-0002, ADR-0007). Retries only before any event was delivered.
class HttpModelProvider final : public core::providers::IModelProvider {
 public:
  HttpModelProvider(net::IHttpClient& client, std::unique_ptr<ProtocolAdapter> adapter, ProviderSettings settings,
                    core::providers::RetryPolicy retry = {});
  ~HttpModelProvider() override;

  HttpModelProvider(const HttpModelProvider&) = delete;
  HttpModelProvider& operator=(const HttpModelProvider&) = delete;
  HttpModelProvider(HttpModelProvider&&) = delete;
  HttpModelProvider& operator=(HttpModelProvider&&) = delete;

  [[nodiscard]] std::string id() const override;
  [[nodiscard]] std::string displayName() const override;
  [[nodiscard]] core::providers::Capabilities capabilities(const std::string& model) const override;
  void listModels(QObject* context, ModelsCallback done) override;
  core::providers::StreamHandle stream(core::providers::ModelRequest request, QObject* context,
                                       core::providers::StreamCallback onEvent) override;
  void cancel(core::providers::StreamHandle handle) override;
  void cancelAll() override;

  // Lists models with explicit settings (e.g. unsaved values from the settings dialog); nullopt key = stored key.
  void listModelsWith(ProviderSettings settings, std::optional<std::string> key, QObject* context, ModelsCallback done);

  void setSettings(ProviderSettings settings);
  [[nodiscard]] ProviderSettings settings() const;
  void setApiKey(std::string key);  // kept in memory only; read from the keychain by the app
  [[nodiscard]] bool hasApiKey() const;
  [[nodiscard]] bool needsApiKey() const;

  struct Shared;  // state shared with network-thread work; outlives this object while requests finish

 private:
  std::shared_ptr<Shared> shared_;
};

}  // namespace od::infra::providers
