#include "MockLlmServer.hpp"

#include <memory>

#include <QPointer>
#include <QTcpSocket>
#include <QTimer>

namespace od::test {

MockLlmServer::MockLlmServer() {
  connect(this, &QTcpServer::newConnection, this, [this] {
    while (QTcpSocket* socket = nextPendingConnection()) {
      // Tiny chunks would otherwise wait on Nagle + delayed ACK (about 100 ms each on macOS).
      socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
      auto buffer = std::make_shared<QByteArray>();
      connect(socket, &QTcpSocket::readyRead, this, [this, socket, buffer] {
        buffer->append(socket->readAll());
        const qsizetype headerEnd = buffer->indexOf("\r\n\r\n");
        if (headerEnd < 0) {
          return;
        }
        Request req;
        const QList<QByteArray> lines = buffer->left(headerEnd).split('\n');
        const QList<QByteArray> first = lines.value(0).trimmed().split(' ');
        req.method = first.value(0);
        req.path = first.value(1);
        qsizetype length = 0;
        for (qsizetype i = 1; i < lines.size(); ++i) {
          const qsizetype colon = lines[i].indexOf(':');
          if (colon > 0) {
            const QByteArray name = lines[i].left(colon).trimmed().toLower();
            const QByteArray value = lines[i].mid(colon + 1).trimmed();
            req.headers[name] = value;
            if (name == "content-length") {
              length = value.toLongLong();
            }
          }
        }
        if (buffer->size() < headerEnd + 4 + length) {
          return;  // wait for the full body
        }
        req.body = buffer->mid(headerEnd + 4, length);
        buffer->clear();
        disconnect(socket, &QTcpSocket::readyRead, this, nullptr);
        requests_.push_back(std::move(req));
        Response r = responses_.empty() ? Response{} : responses_.front();
        if (responses_.size() > 1) {
          responses_.pop_front();
        }
        serve(socket, std::move(r));
      });
    }
  });
  listen(QHostAddress::LocalHost, 0);
}

QByteArray MockLlmServer::baseUrl() const {
  return "http://127.0.0.1:" + QByteArray::number(port());
}

QByteArray MockLlmServer::sse(const QList<std::pair<QByteArray, QByteArray>>& events) {
  QByteArray out;
  for (const auto& [event, data] : events) {
    out += "event: " + event + "\ndata: " + data + "\n\n";
  }
  return out;
}

void MockLlmServer::serve(QTcpSocket* socket, Response r) {
  QByteArray head = "HTTP/1.1 " + QByteArray::number(r.status) + " X\r\n";
  QByteArray total;
  for (const auto& c : r.chunks) {
    total += c;
  }
  for (const auto& [k, v] : r.headers) {
    head += k + ": " + v + "\r\n";
  }
  // An announced length larger than what we send makes a drop look like a truncated body to the client.
  head += "Content-Length: " + QByteArray::number(total.size() + (r.dropAfterChunks ? 100000 : 0)) + "\r\n";
  head += "Connection: close\r\n\r\n";
  socket->write(head);

  auto pending = std::make_shared<QList<QByteArray>>(r.chunks);
  auto finished = std::make_shared<bool>(false);
  connect(socket, &QTcpSocket::disconnected, this, [this, finished] {
    if (!*finished) {
      ++disconnectedEarly_;
    }
  });
  connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
  auto step = std::make_shared<std::function<void()>>();
  QPointer<QTcpSocket> guard(socket);
  std::weak_ptr<std::function<void()>> self = step;  // timers own the step; no self-cycle
  *step = [guard, pending, finished, self, delay = r.chunkDelayMs, drop = r.dropAfterChunks] {
    if (!guard) {
      return;
    }
    if (pending->isEmpty()) {
      *finished = true;
      guard->flush();
      if (drop) {
        guard->abort();
      } else {
        guard->disconnectFromHost();
      }
      return;
    }
    // Without a delay, send every chunk now as its own write: one timer hop per chunk costs about
    // 10 ms each inside QTest::qWaitFor, far more on macOS, and the client still sees many packets.
    do {
      guard->write(pending->takeFirst());
      guard->flush();
    } while (delay == 0 && !pending->isEmpty());
    if (auto next = self.lock()) {
      QTimer::singleShot(delay, guard, [next] { (*next)(); });
    }
  };
  QTimer::singleShot(r.chunkDelayMs, socket, [step] { (*step)(); });
}

}  // namespace od::test
