#include "MockMcpHttpServer.hpp"

#include <memory>

#include <QHostAddress>
#include <QTcpSocket>
#include <QTimer>

namespace od::test {

MockMcpHttpServer::MockMcpHttpServer() {
  listen(QHostAddress::LocalHost, 0);
  connect(this, &QTcpServer::newConnection, this, [this] {
    while (auto* socket = nextPendingConnection()) {
      socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
      auto buffer = std::make_shared<QByteArray>();
      connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
      connect(socket, &QTcpSocket::readyRead, this, [this, socket, buffer] {
        buffer->append(socket->readAll());
        for (;;) {
          const auto headEnd = buffer->indexOf("\r\n\r\n");
          if (headEnd < 0) {
            return;
          }
          const auto head = buffer->left(headEnd);
          const auto lines = head.split('\n');
          const auto requestLine = lines.value(0).trimmed().split(' ');
          Seen s;
          s.method = requestLine.value(0);
          qsizetype length = 0;
          for (qsizetype i = 1; i < lines.size(); ++i) {
            const auto line = lines[i].trimmed();
            const auto colon = line.indexOf(':');
            const auto name = line.left(colon).trimmed().toLower();
            const auto value = line.mid(colon + 1).trimmed();
            if (name == "content-length") {
              length = value.toLongLong();
            } else if (name == "mcp-session-id") {
              s.sessionHeader = value;
            } else if (name == "mcp-protocol-version") {
              s.protocolHeader = value;
            } else if (name == "authorization") {
              s.authorization = value;
            }
          }
          if (buffer->size() < headEnd + 4 + length) {
            return;
          }
          const auto body = buffer->mid(headEnd + 4, length);
          buffer->remove(0, headEnd + 4 + length);
          seen.push_back(s);

          auto respond = [socket](const QByteArray& status, const QByteArray& type, const QByteArray& extra,
                                  const QByteArray& payload) {
            QByteArray r = "HTTP/1.1 " + status + "\r\nContent-Length: " + QByteArray::number(payload.size()) + "\r\n";
            if (!type.isEmpty()) {
              r += "Content-Type: " + type + "\r\n";
            }
            r += extra + "\r\n" + payload;
            socket->write(r);
          };
          if (s.method == "GET") {
            respond("405 Method Not Allowed", {}, {}, {});
            continue;
          }
          if (s.method == "DELETE") {
            respond("200 OK", {}, {}, {});
            continue;
          }
          nlohmann::json m;
          try {
            m = nlohmann::json::parse(body.toStdString());
          } catch (const nlohmann::json::exception&) {
            respond("400 Bad Request", {}, {}, {});
            continue;
          }
          auto reply = logic.handle(m);
          const bool init = m.value("method", std::string()) == "initialize";
          if (!init && s.sessionHeader != "mock-session-1") {
            respond("400 Bad Request", {}, {}, "missing session");
            continue;
          }
          if (reply.out.empty() || reply.crash) {
            respond("202 Accepted", {}, {}, {});
            continue;
          }
          const QByteArray extra = init ? QByteArray("Mcp-Session-Id: mock-session-1\r\n") : QByteArray();
          QByteArray payload;
          QByteArray type;
          if (sseReplies && !init) {
            type = "text/event-stream";
            for (const auto& o : reply.out) {
              payload += "event: message\ndata: " + QByteArray::fromStdString(o.dump()) + "\n\n";
            }
          } else {
            type = "application/json";
            // Notifications that follow a response go first in a batch-free reply: only the response is sent.
            payload = QByteArray::fromStdString(reply.out.front().dump());
          }
          if (reply.delayMs > 0) {
            QTimer::singleShot(reply.delayMs, socket,
                               [respond, type, extra, payload] { respond("200 OK", type, extra, payload); });
          } else {
            respond("200 OK", type, extra, payload);
          }
        }
      });
    }
  });
}

QByteArray MockMcpHttpServer::url() const {
  return "http://127.0.0.1:" + QByteArray::number(serverPort()) + "/mcp";
}

}  // namespace od::test
