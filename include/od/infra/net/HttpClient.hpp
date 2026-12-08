#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QThread>
#include <QUrl>

#include "od/core/util/Inbox.hpp"

namespace od::infra::net {

struct HttpRequest {
  QByteArray method = "POST";
  QUrl url;
  std::vector<std::pair<QByteArray, QByteArray>> headers;
  QByteArray body;
  std::chrono::milliseconds transferTimeout{120000};
  // Off for net.fetch: a redirect to another domain must not bypass the per-domain permission.
  bool followRedirects = true;  // no bytes for this long = timeout
};

struct HttpError {
  enum class Kind : std::uint8_t { None, Network, Timeout, Cancelled };
  Kind kind = Kind::None;  // None also when the server answered with an HTTP error status
  std::string message;
};

struct HttpCallbacks {
  // Lower-case header names. Called once before the first onData.
  std::function<void(int status, const std::map<std::string, std::string>& headers)> onResponse;
  std::function<void(const QByteArray& chunk)> onData;
  std::function<void(const HttpError& error)> onFinished;  // always last, exactly once
};

using HttpRequestId = std::uint64_t;

// Streaming HTTP. Every callback and every scheduled function runs on the client's own thread (ADR-0002).
// The client must outlive anything that captured it.
class IHttpClient {
 public:
  virtual ~IHttpClient() = default;
  virtual HttpRequestId start(HttpRequest request, HttpCallbacks callbacks) = 0;         // call on the client thread
  virtual void abort(HttpRequestId id) = 0;                                              // call on the client thread
  virtual void schedule(std::chrono::milliseconds delay, std::function<void()> fn) = 0;  // any thread
};

// QNetworkAccessManager on a dedicated QThread. Request headers and bodies are never logged.
class QtHttpClient final : public IHttpClient {
 public:
  QtHttpClient();
  ~QtHttpClient() override;  // aborts running requests, stops the thread

  QtHttpClient(const QtHttpClient&) = delete;
  QtHttpClient& operator=(const QtHttpClient&) = delete;
  QtHttpClient(QtHttpClient&&) = delete;
  QtHttpClient& operator=(QtHttpClient&&) = delete;

  HttpRequestId start(HttpRequest request, HttpCallbacks callbacks) override;
  void abort(HttpRequestId id) override;
  void schedule(std::chrono::milliseconds delay, std::function<void()> fn) override;

 private:
  class Worker;
  QThread thread_;
  Worker* worker_;                    // lives on thread_
  core::util::Inbox::Address inbox_;  // runs closures on thread_
};

// True for http(s) URLs; plain http only to loopback hosts, so API keys never travel in clear text.
[[nodiscard]] bool isAllowedEndpoint(const QUrl& url);
[[nodiscard]] bool isLoopbackEndpoint(const QUrl& url);  // localhost / 127.0.0.0/8 / ::1, local servers need no key

}  // namespace od::infra::net
