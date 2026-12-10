#include "od/core/mcp/McpTools.hpp"

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <optional>

namespace od::core::mcp {
namespace {

using nlohmann::json;
using tools::RiskClass;

std::string sanitize(const std::string& s) {
  std::string out;
  for (const char c : s) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    out += ok ? c : '_';
  }
  return out;
}

bool hint(const json& annotations, const char* key) {
  const auto it = annotations.find(key);
  return it != annotations.end() && it->is_boolean() && it->get<bool>();
}

}  // namespace

std::string mcpModelName(const std::string& server, const std::string& tool) {
  auto out = "mcp__" + sanitize(server) + "__" + sanitize(tool);
  if (out.size() > 64) {
    // Keep the end apart: a short hash of the full name makes truncated names unique.
    const auto h = std::hash<std::string>{}(out) % 0xFFFFFFU;
    char suffix[8];
    std::snprintf(suffix, sizeof suffix, "_%06zx", static_cast<std::size_t>(h));
    out = out.substr(0, 57) + suffix;
  }
  return out;
}

tools::ToolResult toToolResult(const json& result, std::size_t maxBytes) {
  tools::ToolResult r;
  r.untrusted = true;
  r.ok = !(result.is_object() && hint(result, "isError"));
  std::string text;
  int images = 0;
  if (result.is_object()) {
    if (const auto c = result.find("content"); c != result.end() && c->is_array()) {
      for (const auto& part : *c) {
        if (!part.is_object()) {
          continue;
        }
        const auto type = part.value("type", std::string());
        if (type == "text") {
          if (!text.empty()) {
            text += '\n';
          }
          text += part.value("text", std::string());
        } else if (type == "image" || type == "audio") {
          ++images;
          text += "\n[" + type + " " + part.value("mimeType", std::string()) + "]";
        } else if (type == "resource" || type == "resource_link") {
          const auto res = part.value("resource", part);
          text += "\n[resource " + res.value("uri", std::string()) + "]";
          if (res.contains("text") && res["text"].is_string()) {
            text += '\n' + res["text"].get<std::string>();
          }
        }
      }
    }
    if (text.empty()) {
      if (const auto s = result.find("structuredContent"); s != result.end()) {
        text = s->dump(2);
      }
    }
  }
  if (text.size() > maxBytes) {
    text.resize(maxBytes);
    text += "\n[truncated]";
  }
  r.text = text.empty() ? std::string(r.ok ? "(no output)" : "(error without a message)") : text;
  r.details = {{"bytes", text.size()}, {"media", images}};
  return r;
}

McpToolAdapter::McpToolAdapter(std::string server, std::string toolName, std::shared_ptr<McpToolState> state,
                               util::Inbox::Address gui)
    : server_(std::move(server)), toolName_(std::move(toolName)), state_(std::move(state)), gui_(std::move(gui)) {}

bool McpToolAdapter::offered() const {
  const std::lock_guard lock(state_->mutex);
  return state_->present;
}

std::string McpToolAdapter::description() const {
  const std::lock_guard lock(state_->mutex);
  // The text comes from the server: the model is told so (spec 8.4).
  return "[MCP server \"" + server_ + "\", untrusted description] " + state_->tool.description;
}

json McpToolAdapter::inputSchema() const {
  const std::lock_guard lock(state_->mutex);
  auto s = state_->tool.inputSchema;
  if (!s.is_object() || s.value("type", std::string()) != "object") {
    s = {{"type", "object"}};
  }
  return s;
}

tools::PreparedCall McpToolAdapter::prepare(const tools::ToolContext& /*context*/, const json& args) const {
  tools::PreparedCall p;
  const std::lock_guard lock(state_->mutex);
  if (!state_->present) {
    p.error = "MCP server " + server_ + " is not connected or no longer offers " + toolName_;
    return p;
  }
  if (!args.is_object()) {
    p.error = "arguments must be an object";
    return p;
  }
  const auto& a = state_->tool.annotations;
  // Annotations are hints from the server; only a trusted server's hints lower the risk (spec 8.4).
  if (state_->trusted && hint(a, "readOnlyHint")) {
    p.risk = RiskClass::Read;
  } else if (state_->trusted && hint(a, "destructiveHint")) {
    p.risk = RiskClass::Delete;
  } else {
    p.risk = RiskClass::ExternalSideEffect;
  }
  p.program = "mcp:" + server_ + ":" + toolName_;
  p.summary = server_ + " · " + toolName_;
  p.preview = {{"server", server_}, {"tool", toolName_}, {"arguments", args}};
  if (!state_->trusted) {
    p.alwaysAsk = true;
    p.askReason = "untrusted MCP server: every call is confirmed";
  }
  const auto fp = state_->tool.fingerprint();
  if (fp != state_->approvedFingerprint) {
    p.alwaysAsk = true;
    p.askReason = state_->approvedFingerprint.empty()
                      ? "new MCP tool that you have not approved yet"
                      : "the tool's description or schema changed since you approved it";
    p.preview["changed"] = true;
  }
  return p;
}

tools::ToolResult McpToolAdapter::execute(const tools::ToolContext& context, const json& args,
                                          const tools::PreparedCall& /*prepared*/) {
  struct Wait {
    std::mutex mutex;
    std::condition_variable cv;
    bool done = false;
    json result;
    McpError error;
    std::int64_t id = 0;
  };
  auto w = std::make_shared<Wait>();
  std::size_t maxBytes = 0;
  const auto tool = toolName_;
  const auto state = state_;
  const bool posted = gui_.post([w, state, tool, args] {
    QPointer<McpConnection> conn;
    {
      const std::lock_guard lock(state->mutex);
      conn = state->connection;
    }
    if (!conn) {
      const std::lock_guard lock(w->mutex);
      w->done = true;
      w->error = {rpc::kDisconnected, "server is gone"};
      w->cv.notify_all();
      return;
    }
    const auto id = conn->callTool(tool, args, [w](const json& result, const McpError& error) {
      const std::lock_guard lock(w->mutex);
      w->done = true;
      w->result = result;
      w->error = error;
      w->cv.notify_all();
    });
    const std::lock_guard lock(w->mutex);
    w->id = id;
  });
  if (!posted) {
    return {false, "the app is shutting down", json::object(), false};
  }
  {
    const std::lock_guard lock(state_->mutex);
    maxBytes = state_->maxResponseBytes;
  }
  std::unique_lock lock(w->mutex);
  bool cancelSent = false;
  std::optional<std::chrono::steady_clock::time_point> cancelledAt;
  while (!w->done) {
    w->cv.wait_for(lock, std::chrono::milliseconds(50));
    if (w->done || context.cancel == nullptr || !context.cancel->load()) {
      continue;
    }
    if (!cancelledAt) {
      cancelledAt = std::chrono::steady_clock::now();
    }
    if (!cancelSent && w->id != 0) {
      cancelSent = true;
      const auto id = w->id;
      lock.unlock();
      gui_.post([state, id] {
        QPointer<McpConnection> conn;
        {
          const std::lock_guard guard(state->mutex);
          conn = state->connection;
        }
        if (conn) {
          conn->cancel(id, "cancelled by the user");
        }
      });
      lock.lock();
    }
    // The GUI thread may be blocked (shutdown) or the server silent: do not hold the worker forever.
    if (std::chrono::steady_clock::now() - *cancelledAt > std::chrono::seconds(2)) {
      tools::ToolResult r;
      r.text = "cancelled";
      r.untrusted = true;
      return r;
    }
  }
  if (w->error) {
    tools::ToolResult r;
    r.ok = false;
    r.text = "MCP error " + std::to_string(w->error.code) + ": " + w->error.message;
    r.details = {{"code", w->error.code}};
    r.untrusted = true;
    return r;
  }
  return toToolResult(w->result, maxBytes);
}

}  // namespace od::core::mcp
