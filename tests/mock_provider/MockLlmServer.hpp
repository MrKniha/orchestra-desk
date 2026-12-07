#pragma once

#include <deque>
#include <map>
#include <vector>

#include <QByteArray>
#include <QList>
#include <QTcpServer>

namespace od::test {

// Minimal HTTP/1.1 server that replays scripted responses, for provider integration tests (spec 13.1).
// Each request takes the next queued response; the last one repeats when the queue runs out.
class MockLlmServer final : public QTcpServer {
 public:
  struct Response {
    int status = 200;
    std::map<QByteArray, QByteArray> headers{{"Content-Type", "text/event-stream"}};
    QList<QByteArray> chunks;  // written one per `chunkDelayMs`
    int chunkDelayMs = 0;
    bool dropAfterChunks = false;  // close abruptly instead of finishing the body
  };

  struct Request {
    QByteArray method;
    QByteArray path;
    std::map<QByteArray, QByteArray> headers;  // lower-case names
    QByteArray body;
  };

  MockLlmServer();
  [[nodiscard]] quint16 port() const { return serverPort(); }
  [[nodiscard]] QByteArray baseUrl() const;

  void enqueue(Response r) { responses_.push_back(std::move(r)); }
  [[nodiscard]] const std::vector<Request>& requests() const { return requests_; }
  [[nodiscard]] int disconnectedEarly() const { return disconnectedEarly_; }  // client hung up mid-response

  // Builds an SSE body from (event, data) pairs.
  [[nodiscard]] static QByteArray sse(const QList<std::pair<QByteArray, QByteArray>>& events);

 private:
  void serve(QTcpSocket* socket, Response r);

  std::deque<Response> responses_;
  std::vector<Request> requests_;
  int disconnectedEarly_ = 0;
};

}  // namespace od::test
