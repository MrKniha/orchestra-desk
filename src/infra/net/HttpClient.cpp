#include "od/infra/net/HttpClient.hpp"

#include <QHostAddress>
#include <QMetaObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QTimer>

namespace od::infra::net {

class QtHttpClient::Worker final : public QObject {
 public:
  HttpRequestId start(HttpRequest request, HttpCallbacks cb) {
    if (nam_ == nullptr) {
      nam_ = new QNetworkAccessManager(this);
    }
    const HttpRequestId id = ++nextId_;
    QNetworkRequest r(request.url);
    for (const auto& [name, value] : request.headers) {
      r.setRawHeader(name, value);
    }
    r.setTransferTimeout(static_cast<int>(request.transferTimeout.count()));
    r.setAttribute(QNetworkRequest::RedirectPolicyAttribute, request.followRedirects
                                                                 ? QNetworkRequest::NoLessSafeRedirectPolicy
                                                                 : QNetworkRequest::ManualRedirectPolicy);
    QNetworkReply* reply = nam_->sendCustomRequest(r, request.method, request.body);
    auto state = std::make_shared<Running>();
    state->reply = reply;
    state->cb = std::move(cb);
    running_[id] = state;

    auto announce = [state] {
      if (state->announced || state->reply == nullptr) {
        return;
      }
      const QVariant status = state->reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
      if (!status.isValid()) {
        return;
      }
      state->announced = true;
      std::map<std::string, std::string> headers;
      for (const auto& [name, value] : state->reply->rawHeaderPairs()) {
        headers[name.toLower().toStdString()] = value.toStdString();
      }
      if (state->cb.onResponse) {
        state->cb.onResponse(status.toInt(), headers);
      }
    };
    connect(reply, &QNetworkReply::metaDataChanged, this, announce);
    connect(reply, &QNetworkReply::readyRead, this, [state, announce] {
      announce();
      const QByteArray chunk = state->reply->readAll();
      if (!chunk.isEmpty() && state->cb.onData) {
        state->cb.onData(chunk);
      }
    });
    connect(reply, &QNetworkReply::finished, this, [this, id, state, announce] {
      announce();
      QNetworkReply* done = state->reply;
      const QByteArray rest = state->aborted ? QByteArray() : done->readAll();
      if (!rest.isEmpty() && state->cb.onData && !state->aborted) {
        state->cb.onData(rest);
      }
      HttpError err;
      const auto code = done->error();
      if (state->aborted) {
        err.kind = HttpError::Kind::Cancelled;
      } else if (code == QNetworkReply::OperationCanceledError) {
        err.kind = HttpError::Kind::Timeout;  // transfer timeout aborts the reply this way
        err.message = "no data received before the timeout";
      } else if (code != QNetworkReply::NoError && !state->announced) {
        err.kind = HttpError::Kind::Network;
        err.message = done->errorString().toStdString();
      } else if (code != QNetworkReply::NoError && code < QNetworkReply::ContentAccessDenied) {
        // Connection-level failure after headers, e.g. the server dropped the stream.
        err.kind = HttpError::Kind::Network;
        err.message = done->errorString().toStdString();
      }
      running_.erase(id);
      done->deleteLater();
      state->reply = nullptr;
      if (state->cb.onFinished) {
        state->cb.onFinished(err);
      }
    });
    return id;
  }

  void abort(HttpRequestId id) {
    const auto it = running_.find(id);
    if (it == running_.end()) {
      return;
    }
    auto state = it->second;
    state->aborted = true;
    if (state->reply != nullptr) {
      state->reply->abort();  // emits finished synchronously
    }
  }

  void abortAll() {
    const auto copy = running_;
    for (const auto& [id, state] : copy) {
      abort(id);
    }
    delete nam_;
    nam_ = nullptr;
  }

 private:
  struct Running {
    QNetworkReply* reply = nullptr;
    HttpCallbacks cb;
    bool announced = false;
    bool aborted = false;
  };

  QNetworkAccessManager* nam_ = nullptr;
  HttpRequestId nextId_ = 0;
  std::map<HttpRequestId, std::shared_ptr<Running>> running_;
};

QtHttpClient::QtHttpClient() : worker_(new Worker), inbox_(core::util::Inbox::of(worker_)) {
  thread_.setObjectName(QStringLiteral("od-network"));
  worker_->moveToThread(&thread_);
  // Runs on the network thread after its event loop has ended: the worker dies on its own thread, and
  // the owner only has to wait() (no blocking queued call, whose handshake TSan cannot see in Qt).
  QObject::connect(
      &thread_, &QThread::finished, worker_,
      [w = worker_] {
        w->abortAll();
        delete w;
      },
      Qt::DirectConnection);
  thread_.start();
}

QtHttpClient::~QtHttpClient() {
  thread_.quit();
  thread_.wait();
}

HttpRequestId QtHttpClient::start(HttpRequest request, HttpCallbacks callbacks) {
  Q_ASSERT(QThread::currentThread() == &thread_);
  return worker_->start(std::move(request), std::move(callbacks));
}

void QtHttpClient::abort(HttpRequestId id) {
  Q_ASSERT(QThread::currentThread() == &thread_);
  worker_->abort(id);
}

void QtHttpClient::schedule(std::chrono::milliseconds delay, std::function<void()> fn) {
  inbox_.post([w = worker_, delay, fn = std::move(fn)]() mutable {
    if (delay.count() <= 0) {
      fn();
    } else {
      QTimer::singleShot(delay, w, std::move(fn));
    }
  });
}

bool isAllowedEndpoint(const QUrl& url) {
  if (!url.isValid() || url.host().isEmpty()) {
    return false;
  }
  const QString scheme = url.scheme().toLower();
  if (scheme == QLatin1String("https")) {
    return true;
  }
  if (scheme != QLatin1String("http")) {
    return false;
  }
  return isLoopbackEndpoint(url);
}

bool isLoopbackEndpoint(const QUrl& url) {
  const QString host = url.host().toLower();
  if (host == QLatin1String("localhost")) {
    return true;
  }
  const QHostAddress addr(host);
  return !addr.isNull() && addr.isLoopback();
}

}  // namespace od::infra::net
