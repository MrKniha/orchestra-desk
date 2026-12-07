#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "od/core/providers/Provider.hpp"

namespace od::core::providers {

// Deterministic provider for tests, demos and offline use (spec 6.2.4). A scenario lists responses that
// stream() serves in turn (cycling); each response is a list of steps:
//   {"text": "..."}                               streamed in chunks of `chunkChars`
//   {"reasoning": true}                           a content-free Reasoning event
//   {"toolUse": {"id": "t1", "name": "x", "input": {...}}}
//   {"error": {"code": "rate_limit", "message": "...", "retryable": true}}   ends the response
//   {"delayMs": 100}                              extra pause
// Response fields: "stopReason" (default end_turn), "usage": {"input": n, "output": n}.
// Without responses it echoes the last user message.
class MockProvider final : public IModelProvider {
 public:
  explicit MockProvider(nlohmann::json scenario = nlohmann::json::object(), std::string id = "mock");

  [[nodiscard]] static MockProvider fromFile(const std::string& path);  // throws on unreadable/invalid JSON

  [[nodiscard]] std::string id() const override { return id_; }
  [[nodiscard]] std::string displayName() const override { return "Mock"; }
  [[nodiscard]] Capabilities capabilities(const std::string& model) const override;
  void listModels(QObject* context, ModelsCallback done) override;
  StreamHandle stream(ModelRequest request, QObject* context, StreamCallback onEvent) override;
  void cancel(StreamHandle handle) override;
  void cancelAll() override;

  [[nodiscard]] const std::vector<ModelRequest>& requests() const noexcept { return requests_; }  // for tests

 private:
  struct Running;
  [[nodiscard]] std::vector<StreamEvent> script(const ModelRequest& request);

  nlohmann::json scenario_;
  std::string id_;
  std::size_t next_ = 0;
  StreamHandle nextHandle_ = 0;
  std::map<StreamHandle, std::shared_ptr<Running>> running_;
  std::vector<ModelRequest> requests_;
  std::shared_ptr<int> alive_ = std::make_shared<int>(0);  // pending timers check it after destruction
};

}  // namespace od::core::providers
