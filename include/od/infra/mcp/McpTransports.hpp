#pragma once

#include <memory>

#include "od/core/mcp/McpConnection.hpp"
#include "od/infra/net/HttpClient.hpp"
#include "od/infra/sandbox/Sandbox.hpp"

namespace od::infra::mcp {

// stdio (spec 8.2): the server runs as a child process in the OS sandbox; one JSON message per line on
// stdin/stdout, stderr goes to the server's log.
[[nodiscard]] std::unique_ptr<core::mcp::IMcpTransport> makeStdioTransport(core::mcp::McpServerConfig config,
                                                                           sandbox::ISandbox& sandbox);

// Streamable HTTP (MCP 2025-03-26+): POST per message, JSON or SSE answers, Mcp-Session-Id, optional GET stream.
[[nodiscard]] std::unique_ptr<core::mcp::IMcpTransport> makeHttpTransport(core::mcp::McpServerConfig config,
                                                                          net::IHttpClient& http);

// Legacy HTTP+SSE (MCP 2024-11-05): GET event stream announces the POST endpoint.
[[nodiscard]] std::unique_ptr<core::mcp::IMcpTransport> makeSseTransport(core::mcp::McpServerConfig config,
                                                                         net::IHttpClient& http);

// Picks one of the above by config.transport. `sandbox` and `http` must outlive the transports.
[[nodiscard]] core::mcp::TransportFactory transportFactory(core::mcp::McpServerConfig config,
                                                           sandbox::ISandbox& sandbox, net::IHttpClient& http);

}  // namespace od::infra::mcp
