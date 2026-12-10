#pragma once

#include <vector>

#include <QByteArray>
#include <QTcpServer>

#include "MockMcpLogic.hpp"

namespace od::test {

// Streamable HTTP MCP server for tests: POST answers with JSON (or SSE when `sseReplies`), GET is 405.
class MockMcpHttpServer final : public QTcpServer {
 public:
  struct Seen {
    QByteArray method;
    QByteArray sessionHeader;
    QByteArray protocolHeader;
    QByteArray authorization;
  };

  MockMcpHttpServer();
  [[nodiscard]] QByteArray url() const;

  MockMcpLogic logic;
  bool sseReplies = false;
  std::vector<Seen> seen;
};

}  // namespace od::test
