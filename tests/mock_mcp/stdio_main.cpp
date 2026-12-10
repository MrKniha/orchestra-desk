// Mock MCP server over stdio (spec 13.1). Dependency-free so it runs inside the OS sandbox.
// Usage: od_mock_mcp_server [--protocol VERSION] [--noise]
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>

#include "MockMcpLogic.hpp"

int main(int argc, char** argv) {
  od::test::MockMcpLogic logic;
  bool noise = false;
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--protocol") == 0 && i + 1 < argc) {
      logic.protocolVersion = argv[++i];
    } else if (std::strcmp(argv[i], "--noise") == 0) {
      noise = true;
    }
  }
  std::cerr << "mock mcp server started" << std::endl;
  std::string line;
  while (std::getline(std::cin, line)) {
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    if (line.empty()) {
      continue;
    }
    nlohmann::json m;
    try {
      m = nlohmann::json::parse(line);
    } catch (const nlohmann::json::exception&) {
      std::cout << R"({"jsonrpc":"2.0","id":null,"error":{"code":-32700,"message":"parse error"}})" << std::endl;
      continue;
    }
    if (noise) {
      std::cout << "this line is not json" << std::endl;
    }
    auto reply = logic.handle(m);
    if (reply.crash) {
      std::cerr << "crashing on request" << std::endl;
      std::_Exit(3);
    }
    if (reply.delayMs > 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(reply.delayMs));
    }
    for (const auto& out : reply.out) {
      std::cout << out.dump() << std::endl;
    }
  }
  return 0;
}
