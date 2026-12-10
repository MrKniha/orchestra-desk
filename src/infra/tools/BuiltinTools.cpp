#include "od/infra/tools/BuiltinTools.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <future>
#include <sstream>
#include <system_error>

#include <QUrl>

#include "od/core/tools/Diff.hpp"
#include "od/core/tools/Paths.hpp"
#include "od/core/util/AtomicFile.hpp"
#include "od/infra/net/HttpClient.hpp"
#include "od/infra/sandbox/Sandbox.hpp"

namespace od::infra::tools {
namespace {

namespace fs = std::filesystem;
using core::tools::ITool;
using core::tools::PreparedCall;
using core::tools::RiskClass;
using core::tools::ToolContext;
using core::tools::ToolResult;
using nlohmann::json;

constexpr std::uintmax_t kMaxReadBytes = 1 << 20;
constexpr std::uintmax_t kMaxDiffBytes = 2 << 20;
constexpr std::size_t kMaxListEntries = 1000;
constexpr std::size_t kMaxFetchBytes = 1 << 20;

std::string str(const json& args, const char* key) {
  const auto it = args.find(key);
  return it != args.end() && it->is_string() ? it->get<std::string>() : std::string();
}

fs::path fromUtf8(const std::string& s) {
  return fs::path(std::u8string_view(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

std::string display(const fs::path& p) {
  const auto u8 = p.generic_u8string();
  return {u8.begin(), u8.end()};
}

// Shared first step of the fs tools: resolve the "path" argument inside the workspace.
bool resolve(const ToolContext& ctx, const json& args, PreparedCall& out, fs::path& resolved,
             const char* fallback = nullptr) {
  std::string requested = str(args, "path");
  if (requested.empty() && fallback != nullptr) {
    requested = fallback;
  }
  std::string error;
  const auto r = core::tools::resolveInside(ctx.roots, requested, error);
  if (!r) {
    out.error = requested.empty() ? "missing argument: path" : error + ": " + requested;
    return false;
  }
  resolved = r->path;
  out.path = r->generic;
  return true;
}

std::string readSome(const fs::path& p, std::uintmax_t max, bool& truncated) {
  std::ifstream f(p, std::ios::binary);
  std::string data(static_cast<std::size_t>(max), '\0');
  f.read(data.data(), static_cast<std::streamsize>(max));
  data.resize(static_cast<std::size_t>(f.gcount()));
  truncated = f.peek() != std::char_traits<char>::eof();
  return data;
}

json schema(json properties, std::vector<std::string> required) {
  return {{"type", "object"},
          {"properties", std::move(properties)},
          {"required", std::move(required)},
          {"additionalProperties", false}};
}

class FsRead final : public ITool {
 public:
  [[nodiscard]] std::string name() const override { return "fs.read"; }
  [[nodiscard]] std::string description() const override {
    return "Read a text file from the workspace (up to 1 MiB).";
  }
  [[nodiscard]] json inputSchema() const override {
    return schema({{"path", {{"type", "string"}, {"description", "Path relative to the workspace"}}}}, {"path"});
  }
  [[nodiscard]] PreparedCall prepare(const ToolContext& ctx, const json& args) const override {
    PreparedCall p;
    p.risk = RiskClass::Read;
    fs::path file;
    if (!resolve(ctx, args, p, file)) {
      return p;
    }
    std::error_code ec;
    if (!fs::is_regular_file(file, ec)) {
      p.error = "not a file: " + *p.path;
    }
    p.summary = "Read " + *p.path;
    return p;
  }
  ToolResult execute(const ToolContext&, const json&, const PreparedCall& p) override {
    bool truncated = false;
    std::string data = readSome(fromUtf8(*p.path), kMaxReadBytes, truncated);
    ToolResult r;
    r.ok = true;
    if (data.find('\0') != std::string::npos) {
      r.text = "(binary file, " + std::to_string(data.size()) + "+ bytes, not shown)";
    } else {
      r.text = std::move(data);
      if (truncated) {
        r.text += "\n[truncated at 1 MiB]";
      }
    }
    r.details = {{"path", *p.path}, {"truncated", truncated}};
    return r;
  }
};

class FsList final : public ITool {
 public:
  [[nodiscard]] std::string name() const override { return "fs.list"; }
  [[nodiscard]] std::string description() const override {
    return "List a workspace directory. Set recursive to include subdirectories (up to 1000 entries).";
  }
  [[nodiscard]] json inputSchema() const override {
    return schema({{"path", {{"type", "string"}, {"description", "Directory relative to the workspace; default ."}}},
                   {"recursive", {{"type", "boolean"}}}},
                  {});
  }
  [[nodiscard]] PreparedCall prepare(const ToolContext& ctx, const json& args) const override {
    PreparedCall p;
    p.risk = RiskClass::Read;
    fs::path dir;
    if (!resolve(ctx, args, p, dir, ".")) {
      return p;
    }
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) {
      p.error = "not a directory: " + *p.path;
    }
    p.summary = "List " + *p.path;
    return p;
  }
  ToolResult execute(const ToolContext& ctx, const json& args, const PreparedCall& p) override {
    const fs::path dir = fromUtf8(*p.path);
    const bool recursive = args.value("recursive", false);
    std::ostringstream out;
    std::size_t n = 0;
    std::error_code ec;
    auto addEntry = [&](const fs::directory_entry& e) {
      const auto rel = e.path().lexically_relative(dir);
      out << display(rel) << (e.is_directory(ec) ? "/" : "") << '\n';
      ++n;
    };
    if (recursive) {
      for (auto it = fs::recursive_directory_iterator(dir, fs::directory_options::skip_permission_denied, ec);
           it != fs::recursive_directory_iterator() && n < kMaxListEntries; it.increment(ec)) {
        if (ctx.cancel != nullptr && ctx.cancel->load()) {
          break;
        }
        addEntry(*it);
      }
    } else {
      for (auto it = fs::directory_iterator(dir, ec); it != fs::directory_iterator() && n < kMaxListEntries;
           it.increment(ec)) {
        addEntry(*it);
      }
    }
    ToolResult r;
    r.ok = true;
    r.text = out.str();
    if (n >= kMaxListEntries) {
      r.text += "[stopped at 1000 entries]\n";
    }
    r.details = {{"path", *p.path}, {"entries", n}};
    return r;
  }
};

class FsWrite final : public ITool {
 public:
  [[nodiscard]] std::string name() const override { return "fs.write"; }
  [[nodiscard]] std::string description() const override {
    return "Create or overwrite a text file in the workspace. The user sees a diff and must approve. "
           "An overwritten file is backed up first.";
  }
  [[nodiscard]] json inputSchema() const override {
    return schema({{"path", {{"type", "string"}}}, {"content", {{"type", "string"}}}}, {"path", "content"});
  }
  [[nodiscard]] PreparedCall prepare(const ToolContext& ctx, const json& args) const override {
    PreparedCall p;
    p.risk = RiskClass::Write;
    fs::path file;
    if (!resolve(ctx, args, p, file)) {
      return p;
    }
    if (!args.contains("content") || !args["content"].is_string()) {
      p.error = "missing argument: content";
      return p;
    }
    const std::string& content = args["content"].get_ref<const std::string&>();
    std::error_code ec;
    const bool exists = fs::exists(file, ec);
    if (exists && !fs::is_regular_file(file, ec)) {
      p.error = "not a regular file: " + *p.path;
      return p;
    }
    std::string before;
    bool tooBig = false;
    if (exists) {
      const auto size = fs::file_size(file, ec);
      tooBig = size > kMaxDiffBytes;
      if (!tooBig) {
        bool truncated = false;
        before = readSome(file, kMaxDiffBytes, truncated);
      }
    }
    const auto diff =
        tooBig ? core::tools::DiffResult{"(existing file too large to diff)", 0, 0, true}
               : core::tools::unifiedDiff(before, content, exists ? "a/" + *p.path : "/dev/null", "b/" + *p.path);
    p.summary = (exists ? "Modify " : "Create ") + *p.path;
    p.preview = {{"kind", exists ? "modify" : "create"},
                 {"path", *p.path},
                 {"diff", diff.unified},
                 {"added", diff.added},
                 {"removed", diff.removed},
                 {"sizeBefore", exists ? json(fs::file_size(file, ec)) : json(nullptr)},
                 {"sizeAfter", content.size()}};
    return p;
  }
  ToolResult execute(const ToolContext& ctx, const json& args, const PreparedCall& p) override {
    const fs::path file = fromUtf8(*p.path);
    ToolResult r;
    r.details = p.preview;
    try {
      std::error_code ec;
      if (fs::exists(file, ec)) {
        r.details["backup"] = display(core::tools::backupFile(file, ctx.backupDir));
      }
      if (file.has_parent_path()) {
        fs::create_directories(file.parent_path());
      }
      core::util::writeFileAtomic(file, args["content"].get_ref<const std::string&>());
      r.ok = true;
      r.text =
          "Wrote " + *p.path + " (" + std::to_string(args["content"].get_ref<const std::string&>().size()) + " bytes)";
    } catch (const std::exception& e) {
      r.text = std::string("write failed: ") + e.what();
    }
    return r;
  }
};

class FsDelete final : public ITool {
 public:
  [[nodiscard]] std::string name() const override { return "fs.delete"; }
  [[nodiscard]] std::string description() const override {
    return "Delete a file or directory in the workspace. Always backed up first; the user must approve.";
  }
  [[nodiscard]] json inputSchema() const override { return schema({{"path", {{"type", "string"}}}}, {"path"}); }
  [[nodiscard]] PreparedCall prepare(const ToolContext& ctx, const json& args) const override {
    PreparedCall p;
    p.risk = RiskClass::Delete;
    fs::path target;
    if (!resolve(ctx, args, p, target)) {
      return p;
    }
    std::error_code ec;
    if (!fs::exists(fs::symlink_status(target, ec))) {
      p.error = "does not exist: " + *p.path;
      return p;
    }
    for (const auto& root : ctx.roots) {
      if (fs::equivalent(target, root, ec)) {
        p.error = "refusing to delete the workspace root";
        return p;
      }
    }
    json files = json::array();
    std::size_t count = 0;
    if (fs::is_directory(target, ec)) {
      for (auto it = fs::recursive_directory_iterator(target, ec); it != fs::recursive_directory_iterator();
           it.increment(ec)) {
        if (++count <= 200) {
          files.push_back(display(it->path().lexically_relative(target)));
        }
      }
    } else {
      count = 1;
    }
    p.summary = "Delete " + *p.path + (count > 1 ? " (" + std::to_string(count) + " entries)" : "");
    p.preview = {{"kind", "delete"}, {"path", *p.path}, {"entries", count}, {"files", files}};
    return p;
  }
  ToolResult execute(const ToolContext& ctx, const json&, const PreparedCall& p) override {
    const fs::path target = fromUtf8(*p.path);
    ToolResult r;
    r.details = p.preview;
    try {
      r.details["backup"] = display(core::tools::backupFile(target, ctx.backupDir));
      fs::remove_all(target);
      r.ok = true;
      r.text = "Deleted " + *p.path + " (backup kept)";
    } catch (const std::exception& e) {
      r.text = std::string("delete failed: ") + e.what();
    }
    return r;
  }
};

class ProcessRun final : public ITool {
 public:
  explicit ProcessRun(const BuiltinToolsConfig& c) : config_(c) {}
  [[nodiscard]] std::string name() const override { return "process.run"; }
  [[nodiscard]] std::string description() const override {
    return "Run a program (no shell) in the workspace inside the OS sandbox. Arguments are passed as a list. "
           "The workspace is read-only unless writable is true; there is no network unless network is true. "
           "The user must approve.";
  }
  [[nodiscard]] json inputSchema() const override {
    return schema({{"program", {{"type", "string"}}},
                   {"args", {{"type", "array"}, {"items", {{"type", "string"}}}}},
                   {"writable", {{"type", "boolean"}}},
                   {"network", {{"type", "boolean"}}},
                   {"timeoutSeconds", {{"type", "integer"}, {"minimum", 1}, {"maximum", 3600}}}},
                  {"program"});
  }
  [[nodiscard]] PreparedCall prepare(const ToolContext& ctx, const json& args) const override {
    PreparedCall p;
    p.risk = RiskClass::Execute;
    const std::string program = str(args, "program");
    if (program.empty()) {
      p.error = "missing argument: program";
      return p;
    }
    std::vector<std::string> list;
    if (const auto it = args.find("args"); it != args.end()) {
      if (!it->is_array()) {
        p.error = "args must be a list of strings";
        return p;
      }
      for (const auto& a : *it) {
        if (!a.is_string()) {
          p.error = "args must be a list of strings";
          return p;
        }
        list.push_back(a.get<std::string>());
      }
    }
    if (ctx.roots.empty()) {
      p.error = "no workspace is configured";
      return p;
    }
    sandbox::ISandbox* box = chooseSandbox();
    if (box == nullptr) {
      p.error = "no OS sandbox is available, and running without one is not enabled in Settings";
      return p;
    }
    // Permission rules match the program's file name, never the whole command line (spec 11.2).
    p.program = display(fromUtf8(program).filename());
    p.sandboxed = box->confines();
    std::string command = program;
    for (const auto& a : list) {
      command += " " + a;
    }
    p.summary = "Run " + command;
    p.preview = {{"kind", "execute"},
                 {"program", program},
                 {"args", list},
                 {"sandbox", box->name()},
                 {"writableWorkspace", args.value("writable", false)},
                 {"network", args.value("network", false)},
                 {"workingDirectory", display(ctx.roots.front())}};
    return p;
  }
  ToolResult execute(const ToolContext& ctx, const json& args, const PreparedCall& p) override {
    ToolResult r;
    r.untrusted = true;  // program output is outside content
    sandbox::ISandbox* box = chooseSandbox();
    if (box == nullptr) {
      r.text = "no sandbox available";
      return r;
    }
    sandbox::SandboxSpec spec;
    spec.workspace = ctx.roots.front();
    spec.writableWorkspace = args.value("writable", false);
    spec.network = args.value("network", false);
    sandbox::RunOptions options;
    options.timeout = std::chrono::seconds(std::clamp(args.value("timeoutSeconds", 120), 1, 3600));
    options.maxOutputBytes = 256 * 1024;
    options.cancel = ctx.cancel;
    const auto res = sandbox::run(*box, spec, p.preview["program"].get<std::string>(),
                                  p.preview["args"].get<std::vector<std::string>>(), options);
    r.ok = res.started && !res.timedOut && !res.cancelled && !res.crashed && res.exitCode == 0;
    std::string text;
    if (!res.started) {
      text = "failed to start: " + res.error;
    } else {
      text = "exit code " + std::to_string(res.exitCode) + (res.error.empty() ? "" : " (" + res.error + ")") + "\n";
      text += "--- stdout ---\n" + res.out + "\n--- stderr ---\n" + res.err;
      if (res.truncated) {
        text += "\n[output truncated]";
      }
    }
    r.text = text;
    r.details = p.preview;
    r.details["exitCode"] = res.exitCode;
    r.details["timedOut"] = res.timedOut;
    r.details["cancelled"] = res.cancelled;
    return r;
  }

 private:
  [[nodiscard]] sandbox::ISandbox* chooseSandbox() const {
    if (config_.sandbox != nullptr && config_.sandbox->available()) {
      return config_.sandbox;
    }
    if (config_.unconfined != nullptr && config_.allowUnsandboxed && config_.allowUnsandboxed()) {
      return config_.unconfined;
    }
    return nullptr;
  }
  BuiltinToolsConfig config_;
};

class NetFetch final : public ITool {
 public:
  explicit NetFetch(net::IHttpClient* http) : http_(http) {}
  [[nodiscard]] std::string name() const override { return "net.fetch"; }
  [[nodiscard]] std::string description() const override {
    return "Fetch a web page or file over HTTPS (GET, up to 1 MiB). Redirects are not followed; the response "
           "names the new location. The user approves each domain.";
  }
  [[nodiscard]] json inputSchema() const override { return schema({{"url", {{"type", "string"}}}}, {"url"}); }
  [[nodiscard]] PreparedCall prepare(const ToolContext&, const json& args) const override {
    PreparedCall p;
    p.risk = RiskClass::Network;
    const QUrl url(QString::fromStdString(str(args, "url")), QUrl::StrictMode);
    if (!url.isValid() || url.host().isEmpty() || !net::isAllowedEndpoint(url)) {
      p.error = "only valid https URLs are allowed (http only for localhost)";
      return p;
    }
    if (http_ == nullptr) {
      p.error = "network is not available";
      return p;
    }
    p.domain = url.host().toLower().toStdString();
    p.summary = "Fetch " + url.toDisplayString().toStdString();
    // Spec 11.6.6: data in a URL may be exfiltration; the dialog highlights it.
    p.preview = {{"kind", "network"},
                 {"url", url.toString().toStdString()},
                 {"domain", *p.domain},
                 {"carriesData", url.hasQuery() || url.hasFragment() || url.path().size() > 100}};
    return p;
  }
  ToolResult execute(const ToolContext& ctx, const json&, const PreparedCall& p) override {
    struct Shared {
      std::promise<void> done;
      int status = 0;
      std::string location;
      std::string contentType;
      std::string body;
      bool truncated = false;
      std::string error;
    };
    auto shared = std::make_shared<Shared>();
    net::HttpRequest req;
    req.method = "GET";
    req.url = QUrl(QString::fromStdString(p.preview["url"].get<std::string>()));
    req.followRedirects = false;
    req.transferTimeout = std::chrono::seconds(30);
    req.headers.emplace_back("User-Agent", "OrchestraDesk");
    auto id = std::make_shared<std::atomic<net::HttpRequestId>>(0);
    http_->schedule(std::chrono::milliseconds(0), [this, shared, req, id]() mutable {
      net::HttpCallbacks cb;
      cb.onResponse = [shared](int status, const std::map<std::string, std::string>& headers) {
        shared->status = status;
        if (auto it = headers.find("location"); it != headers.end()) {
          shared->location = it->second;
        }
        if (auto it = headers.find("content-type"); it != headers.end()) {
          shared->contentType = it->second;
        }
      };
      cb.onData = [shared](const QByteArray& chunk) {
        const std::size_t room = kMaxFetchBytes - std::min(kMaxFetchBytes, shared->body.size());
        shared->body.append(chunk.constData(), std::min(room, static_cast<std::size_t>(chunk.size())));
        shared->truncated = shared->truncated || static_cast<std::size_t>(chunk.size()) > room;
      };
      cb.onFinished = [shared](const net::HttpError& err) {
        if (err.kind != net::HttpError::Kind::None) {
          shared->error = err.message.empty() ? "request failed" : err.message;
        }
        shared->done.set_value();
      };
      id->store(http_->start(std::move(req), std::move(cb)));
    });
    auto future = shared->done.get_future();
    while (future.wait_for(std::chrono::milliseconds(50)) != std::future_status::ready) {
      if (ctx.cancel != nullptr && ctx.cancel->load()) {
        http_->schedule(std::chrono::milliseconds(0), [this, id] { http_->abort(id->load()); });
        future.wait();
        break;
      }
    }
    ToolResult r;
    r.untrusted = true;
    r.details = {{"url", p.preview["url"]},
                 {"status", shared->status},
                 {"contentType", shared->contentType},
                 {"bytes", shared->body.size()},
                 {"truncated", shared->truncated}};
    if (!shared->error.empty()) {
      r.text = "fetch failed: " + shared->error;
      return r;
    }
    if (shared->status >= 300 && shared->status < 400) {
      r.text = "HTTP " + std::to_string(shared->status) + " redirect to " + shared->location +
               " (not followed; fetch that URL to continue)";
      return r;
    }
    r.ok = shared->status >= 200 && shared->status < 300;
    r.text = "HTTP " + std::to_string(shared->status) + " " + shared->contentType + "\n" + shared->body;
    if (shared->truncated) {
      r.text += "\n[truncated at 1 MiB]";
    }
    return r;
  }

 private:
  net::IHttpClient* http_;
};

}  // namespace

void registerBuiltinTools(core::tools::ToolRegistry& registry, const BuiltinToolsConfig& config) {
  registry.add(std::make_unique<FsRead>());
  registry.add(std::make_unique<FsList>());
  registry.add(std::make_unique<FsWrite>());
  registry.add(std::make_unique<FsDelete>());
  registry.add(std::make_unique<ProcessRun>(config));
  registry.add(std::make_unique<NetFetch>(config.http));
}

}  // namespace od::infra::tools
