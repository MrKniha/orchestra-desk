#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

class QProcess;

namespace od::infra::sandbox {

// What a confined process may do (spec 11.3). The spec's profiles map to two axes:
// read_only_workspace / workspace_rw = writableWorkspace, no_network / network_allowlist = network.
struct SandboxSpec {
  std::filesystem::path workspace;  // working directory; the only place it may write
  bool writableWorkspace = false;
  // OS sandboxes cannot filter by domain, so an allowlist means "network on"; net.fetch checks domains itself.
  bool network = false;
  std::chrono::seconds cpuTime{120};
  std::uint64_t memoryBytes = std::uint64_t{2} << 30;
  int maxProcesses = 64;  // processes the command may add
  std::uint64_t maxFileBytes = std::uint64_t{1} << 30;
  std::vector<std::filesystem::path> readOnlyPaths{};  // extra folders it may read (a skill's own files)
};

// The per-run part of a sandbox: keeps OS objects (job handles, attribute lists) alive while the process runs.
class Confinement {
 public:
  virtual ~Confinement() = default;  // releases OS objects; on Windows closing the job kills what is left
  virtual void started(std::int64_t pid) = 0;
  // Ends the whole process tree. Safe to call from any thread, more than once. Graceful first where the OS
  // allows it; `force` skips that.
  virtual void killTree(bool force) = 0;
};

class ISandbox {
 public:
  virtual ~ISandbox() = default;
  [[nodiscard]] virtual std::string name() const = 0;
  [[nodiscard]] virtual bool available() const = 0;
  [[nodiscard]] virtual bool confines() const { return true; }  // false only for the explicit no-sandbox runner
  // Sets program, arguments and process modifiers on `process` so that it runs `program args` confined by `spec`.
  // `program` must be an absolute path.
  virtual std::unique_ptr<Confinement> prepare(QProcess& process, const SandboxSpec& spec,
                                               const std::filesystem::path& program,
                                               const std::vector<std::string>& args) = 0;
};

// bubblewrap on Linux, sandbox-exec on macOS, AppContainer + Job Object on Windows.
[[nodiscard]] std::unique_ptr<ISandbox> makePlatformSandbox();
// Resource limits and process-tree control only. Used only when the user explicitly allows running without a
// sandbox (spec 11.3); every such run is audited.
[[nodiscard]] std::unique_ptr<ISandbox> makeUnconfined();

// Absolute paths as they are; "./x" or "dir/x" relative to `workspace`; a bare name via PATH. Empty if not found.
[[nodiscard]] std::filesystem::path resolveProgram(const std::string& program, const std::filesystem::path& workspace);

// Environment for confined processes: a small allowlist plus `extra`, never the app's secrets (spec 11.3).
[[nodiscard]] std::map<std::string, std::string> filteredEnvironment(const std::map<std::string, std::string>& extra);

struct RunOptions {
  std::chrono::milliseconds timeout{std::chrono::minutes(5)};
  std::size_t maxOutputBytes = 1 << 20;  // per stream; the rest is dropped and `truncated` set
  std::map<std::string, std::string> extraEnv;
  const std::atomic<bool>* cancel = nullptr;  // checked every 50 ms
};

struct RunResult {
  bool started = false;
  std::string error;  // why it did not start, or what ended it
  int exitCode = -1;
  bool crashed = false;
  bool timedOut = false;
  bool cancelled = false;
  std::string out;
  std::string err;
  bool truncated = false;
};

// Runs a command to completion on the calling thread (no event loop needed). Resolves `program` via PATH.
// Timeout and cancel end the whole process tree: graceful, then forced after 500 ms (spec 11.5).
[[nodiscard]] RunResult run(ISandbox& sandbox, const SandboxSpec& spec, const std::string& program,
                            const std::vector<std::string>& args, const RunOptions& options = {});

}  // namespace od::infra::sandbox
