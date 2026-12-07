#include "od/infra/providers/HttpModelProvider.hpp"

#include <atomic>
#include <map>
#include <random>

#include <QDateTime>

#include "od/core/util/Inbox.hpp"

namespace od::infra::providers {

using core::providers::StreamEvent;
using Kind = StreamEvent::Kind;

namespace {

bool isTerminal(const StreamEvent& e) {
  return e.kind == Kind::MessageEnd || e.kind == Kind::Error;
}

StreamEvent makeError(std::string code, std::string message, bool retryable) {
  StreamEvent e;
  e.kind = Kind::Error;
  e.errorCode = std::move(code);
  e.text = std::move(message);
  e.retryable = retryable;
  return e;
}

constexpr qsizetype kMaxErrorBody = 64 * 1024;

}  // namespace

struct HttpModelProvider::Shared {
  net::IHttpClient& client;
  std::unique_ptr<ProtocolAdapter> adapter;
  core::providers::RetryPolicy retry;

  mutable std::mutex mutex;  // guards settings, key, streams
  ProviderSettings settings;
  std::string apiKey;

  struct Stream {
    core::providers::StreamHandle handle = 0;
    core::util::Inbox::Address inbox;  // the caller's thread
    core::providers::StreamCallback onEvent;
    core::providers::ModelRequest request;
    std::atomic<bool> cancelled{false};
    // Network thread only:
    int attempt = 0;
    bool delivered = false;
    bool attemptDone = false;
    int status = 0;
    QByteArray errorBody;
    std::optional<std::chrono::milliseconds> retryAfter;
    std::unique_ptr<StreamDecoder> decoder;
    net::HttpRequestId httpId = 0;
  };
  std::map<core::providers::StreamHandle, std::shared_ptr<Stream>> streams;
  core::providers::StreamHandle nextHandle = 0;
  std::mt19937 rng{std::random_device{}()};  // network thread only

  Shared(net::IHttpClient& c, std::unique_ptr<ProtocolAdapter> a, ProviderSettings s, core::providers::RetryPolicy r)
      : client(c), adapter(std::move(a)), retry(r), settings(std::move(s)) {}

  void forget(core::providers::StreamHandle h) {
    const std::lock_guard lock(mutex);
    streams.erase(h);
  }

  // Network thread. Hands events to the caller's thread; the callback re-checks cancellation there.
  void deliver(const std::shared_ptr<Stream>& s, std::vector<StreamEvent> events) {
    if (events.empty() || s->cancelled) {
      return;
    }
    s->delivered = true;
    const bool terminal = isTerminal(events.back());
    if (terminal) {
      s->attemptDone = true;
      forget(s->handle);
    }
    s->inbox.post([s, events = std::move(events)] {
      for (const auto& e : events) {
        if (s->cancelled) {
          return;
        }
        s->onEvent(e);
      }
    });
  }

  // Network thread. Retries a failed attempt when allowed, otherwise reports the error.
  void fail(const std::shared_ptr<Stream>& s, StreamEvent error, const std::shared_ptr<Shared>& self) {
    s->attemptDone = true;
    std::uniform_real_distribution<double> dist(0.0, 1.0);
    const auto delay = retry.nextDelay(s->attempt, error.retryable, s->delivered, s->retryAfter, dist(rng));
    if (delay && !s->cancelled) {
      client.schedule(*delay, [self, s] { self->startAttempt(s, self); });
      return;
    }
    deliver(s, {std::move(error)});
  }

  // Network thread.
  void startAttempt(const std::shared_ptr<Stream>& s, const std::shared_ptr<Shared>& self) {
    if (s->cancelled) {
      return;
    }
    ++s->attempt;
    const int attempt = s->attempt;
    s->attemptDone = false;
    s->status = 0;
    s->errorBody.clear();
    s->retryAfter.reset();
    s->decoder = adapter->decoder();

    ProviderSettings cfg;
    std::string key;
    {
      const std::lock_guard lock(mutex);
      cfg = settings;
      key = apiKey;
    }
    net::HttpRequest request = adapter->streamRequest(s->request, cfg, key);
    if (!net::isAllowedEndpoint(request.url)) {
      deliver(s, {makeError("invalid_request", "endpoint must use https (http only for localhost)", false)});
      return;
    }
    if (adapter->needsApiKey() && key.empty() && !net::isLoopbackEndpoint(request.url)) {
      deliver(s, {makeError("auth", "missing API key", false)});
      return;
    }

    net::HttpCallbacks cb;
    cb.onResponse = [s, attempt](int status, const std::map<std::string, std::string>& headers) {
      if (s->attempt != attempt) {
        return;
      }
      s->status = status;
      if (const auto it = headers.find("retry-after"); it != headers.end()) {
        s->retryAfter = core::providers::parseRetryAfter(it->second, QDateTime::currentSecsSinceEpoch());
      }
    };
    cb.onData = [this, self, s, attempt](const QByteArray& chunk) {
      if (s->attempt != attempt || s->attemptDone || s->cancelled) {
        return;
      }
      if (s->status < 200 || s->status >= 300) {
        if (s->errorBody.size() < kMaxErrorBody) {
          s->errorBody.append(chunk.left(kMaxErrorBody - s->errorBody.size()));
        }
        return;
      }
      std::vector<StreamEvent> events;
      s->decoder->feed(std::string_view(chunk.constData(), static_cast<std::size_t>(chunk.size())), events);
      if (!events.empty() && events.back().kind == Kind::Error) {
        StreamEvent err = std::move(events.back());
        events.pop_back();
        deliver(s, std::move(events));
        const auto id = s->httpId;
        fail(s, std::move(err), self);
        client.abort(id);
        return;
      }
      deliver(s, std::move(events));
    };
    cb.onFinished = [this, self, s, attempt](const net::HttpError& err) {
      if (s->attempt != attempt || s->attemptDone || s->cancelled) {
        return;
      }
      switch (err.kind) {
        case net::HttpError::Kind::Cancelled:
          return;
        case net::HttpError::Kind::Timeout:
          fail(s, makeError("timeout", err.message, true), self);
          return;
        case net::HttpError::Kind::Network:
          fail(s, makeError("network", err.message, true), self);
          return;
        case net::HttpError::Kind::None:
          break;
      }
      if (s->status < 200 || s->status >= 300) {
        fail(s, errorFromHttp(s->status, s->errorBody), self);
        return;
      }
      std::vector<StreamEvent> events;
      s->decoder->finish(events);
      if (!events.empty() && events.back().kind == Kind::Error) {
        StreamEvent e = std::move(events.back());
        events.pop_back();
        deliver(s, std::move(events));
        fail(s, std::move(e), self);
        return;
      }
      deliver(s, std::move(events));
    };
    s->httpId = client.start(std::move(request), std::move(cb));
  }
};

HttpModelProvider::HttpModelProvider(net::IHttpClient& client, std::unique_ptr<ProtocolAdapter> adapter,
                                     ProviderSettings settings, core::providers::RetryPolicy retry)
    : shared_(std::make_shared<Shared>(client, std::move(adapter), std::move(settings), retry)) {}

HttpModelProvider::~HttpModelProvider() {
  cancelAll();
}

std::string HttpModelProvider::id() const {
  const std::lock_guard lock(shared_->mutex);
  return shared_->settings.id;
}

std::string HttpModelProvider::displayName() const {
  const std::lock_guard lock(shared_->mutex);
  return shared_->settings.displayName;
}

core::providers::Capabilities HttpModelProvider::capabilities(const std::string& model) const {
  return shared_->adapter->capabilities(model);
}

void HttpModelProvider::setSettings(ProviderSettings settings) {
  const std::lock_guard lock(shared_->mutex);
  settings.id = shared_->settings.id;  // identity is fixed
  shared_->settings = std::move(settings);
}

ProviderSettings HttpModelProvider::settings() const {
  const std::lock_guard lock(shared_->mutex);
  return shared_->settings;
}

void HttpModelProvider::setApiKey(std::string key) {
  const std::lock_guard lock(shared_->mutex);
  shared_->apiKey = std::move(key);
}

bool HttpModelProvider::hasApiKey() const {
  const std::lock_guard lock(shared_->mutex);
  return !shared_->apiKey.empty();
}

bool HttpModelProvider::needsApiKey() const {
  return shared_->adapter->needsApiKey();
}

void HttpModelProvider::listModels(QObject* context, ModelsCallback done) {
  listModelsWith(settings(), std::nullopt, context, std::move(done));
}

void HttpModelProvider::listModelsWith(ProviderSettings cfg, std::optional<std::string> keyOverride, QObject* context,
                                       ModelsCallback done) {
  auto self = shared_;
  std::string key;
  {
    const std::lock_guard lock(self->mutex);
    key = keyOverride ? *keyOverride : self->apiKey;
  }
  auto finish = [inbox = core::util::Inbox::of(context), done = std::move(done)](
                    std::vector<core::providers::ModelInfo> models, std::string error) {
    inbox.post(
        [done, models = std::move(models), error = std::move(error)]() mutable { done(std::move(models), error); });
  };
  self->client.schedule(std::chrono::milliseconds(0), [self, cfg = std::move(cfg), key = std::move(key), finish] {
    net::HttpRequest req = self->adapter->modelsRequest(cfg, key);
    if (!net::isAllowedEndpoint(req.url)) {
      finish({}, "endpoint must use https (http only for localhost)");
      return;
    }
    auto bodyBuf = std::make_shared<QByteArray>();
    auto status = std::make_shared<int>(0);
    net::HttpCallbacks cb;
    cb.onResponse = [status](int s, const std::map<std::string, std::string>&) { *status = s; };
    cb.onData = [bodyBuf](const QByteArray& chunk) {
      if (bodyBuf->size() < 8 * 1024 * 1024) {
        bodyBuf->append(chunk);
      }
    };
    cb.onFinished = [self, bodyBuf, status, finish](const net::HttpError& err) {
      if (err.kind != net::HttpError::Kind::None) {
        finish({}, err.message.empty() ? "request failed" : err.message);
        return;
      }
      if (*status < 200 || *status >= 300) {
        finish({}, errorFromHttp(*status, *bodyBuf).text);
        return;
      }
      try {
        finish(self->adapter->parseModels(*bodyBuf), {});
      } catch (const std::exception& e) {
        finish({}, std::string("invalid model list: ") + e.what());
      }
    };
    self->client.start(std::move(req), std::move(cb));
  });
}

core::providers::StreamHandle HttpModelProvider::stream(core::providers::ModelRequest request, QObject* context,
                                                        core::providers::StreamCallback onEvent) {
  auto s = std::make_shared<Shared::Stream>();
  s->inbox = core::util::Inbox::of(context);
  s->onEvent = std::move(onEvent);
  s->request = std::move(request);
  {
    const std::lock_guard lock(shared_->mutex);
    s->handle = ++shared_->nextHandle;
    shared_->streams[s->handle] = s;
  }
  auto self = shared_;
  self->client.schedule(std::chrono::milliseconds(0), [self, s] { self->startAttempt(s, self); });
  return s->handle;
}

void HttpModelProvider::cancel(core::providers::StreamHandle handle) {
  std::shared_ptr<Shared::Stream> s;
  {
    const std::lock_guard lock(shared_->mutex);
    const auto it = shared_->streams.find(handle);
    if (it == shared_->streams.end()) {
      return;
    }
    s = it->second;
    shared_->streams.erase(it);
  }
  s->cancelled = true;
  auto self = shared_;
  self->client.schedule(std::chrono::milliseconds(0), [self, s] {
    if (s->httpId != 0) {
      self->client.abort(s->httpId);
    }
  });
}

void HttpModelProvider::cancelAll() {
  std::vector<core::providers::StreamHandle> handles;
  {
    const std::lock_guard lock(shared_->mutex);
    for (const auto& [h, s] : shared_->streams) {
      handles.push_back(h);
    }
  }
  for (const auto h : handles) {
    cancel(h);
  }
}

}  // namespace od::infra::providers
