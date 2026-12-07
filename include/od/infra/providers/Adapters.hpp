#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <QByteArray>

#include "od/core/providers/Provider.hpp"
#include "od/infra/net/HttpClient.hpp"

namespace od::infra::providers {

using core::providers::Capabilities;
using core::providers::ModelInfo;
using core::providers::ModelRequest;
using core::providers::StreamEvent;

struct ProviderSettings {
  std::string id;           // "anthropic", "openai", "ollama"
  std::string displayName;  // shown in UI
  std::string baseUrl;
  std::string model;
  int maxOutputTokens = 0;  // 0 = adapter default
};

// Turns raw response bytes of one streaming attempt into normalized events. Not thread-safe; one per attempt.
class StreamDecoder {
 public:
  virtual ~StreamDecoder() = default;
  virtual void feed(std::string_view bytes, std::vector<StreamEvent>& out) = 0;
  // End of body. Emits MessageEnd, or a retryable `protocol` Error if the stream stopped early.
  virtual void finish(std::vector<StreamEvent>& out) = 0;
};

// Wire format of one provider family (spec 6.2). Pure: no I/O, fully unit-testable.
class ProtocolAdapter {
 public:
  virtual ~ProtocolAdapter() = default;
  [[nodiscard]] virtual bool needsApiKey() const = 0;
  [[nodiscard]] virtual std::string defaultBaseUrl() const = 0;
  [[nodiscard]] virtual Capabilities capabilities(const std::string& model) const = 0;
  [[nodiscard]] virtual net::HttpRequest streamRequest(const ModelRequest& request, const ProviderSettings& settings,
                                                       const std::string& apiKey) const = 0;
  [[nodiscard]] virtual net::HttpRequest modelsRequest(const ProviderSettings& settings,
                                                       const std::string& apiKey) const = 0;
  [[nodiscard]] virtual std::vector<ModelInfo> parseModels(const QByteArray& body) const = 0;  // throws on bad JSON
  [[nodiscard]] virtual std::unique_ptr<StreamDecoder> decoder() const = 0;
};

[[nodiscard]] std::unique_ptr<ProtocolAdapter> makeAnthropicAdapter();
[[nodiscard]] std::unique_ptr<ProtocolAdapter> makeOpenAiAdapter();
[[nodiscard]] std::unique_ptr<ProtocolAdapter> makeOllamaAdapter();

// Error event for a non-2xx answer. Reads the message from the usual JSON error shapes; never echoes headers.
[[nodiscard]] StreamEvent errorFromHttp(int status, const QByteArray& body);

}  // namespace od::infra::providers
