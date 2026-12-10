// Fuzz target: MCP server configuration and the Claude Desktop import (spec 8.1, 8.3, 13.7). Invariants: never
// throws; an accepted server has a valid name, a known transport and what that transport needs; imported servers
// are never trusted.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

#include "McpManager.hpp"

namespace {

void check(const nlohmann::json& entry) {
  std::string error;
  const auto c = od::app::McpManager::parseServer(entry, nlohmann::json::object(), error);
  if (!c) {
    if (error.empty()) std::abort();
    return;
  }
  if (c->name.empty() || c->name.size() > 32) std::abort();
  if (c->transport == "stdio" ? c->command.empty() : (c->transport != "http" && c->transport != "sse")) std::abort();
  if (c->transport != "stdio" && c->url.empty()) std::abort();
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const std::string_view text(reinterpret_cast<const char*>(data), size);
  const auto doc = nlohmann::json::parse(text, nullptr, false);
  if (doc.is_discarded()) return 0;
  if (doc.is_array()) {
    for (const auto& entry : doc) check(entry);
  } else {
    check(doc);
  }
  std::vector<std::string> problems;
  const auto imported = od::app::McpManager::importClaudeDesktop(doc, problems);
  for (const auto& entry : imported) {
    if (entry.value("trusted", true)) std::abort();
    check(entry);
  }
  return 0;
}
