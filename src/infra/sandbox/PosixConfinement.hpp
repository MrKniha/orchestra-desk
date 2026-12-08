#pragma once

#include <atomic>
#include <filesystem>
#include <string>
#include <vector>

#include <sys/resource.h>

#include "od/infra/sandbox/Sandbox.hpp"

class QProcess;

namespace od::infra::sandbox::detail {

// Runs the child in its own session (so the whole tree is one process group) with rlimits from the spec.
class PosixConfinement : public Confinement {
 public:
  // Installs the child-process modifier on `process`.
  PosixConfinement(QProcess& process, const SandboxSpec& spec);
  void started(std::int64_t pid) override;
  void killTree(bool force) override;

 private:
  std::atomic<std::int64_t> pgid_{0};
};

// Number of processes the current real user has, for a per-user RLIMIT_NPROC that still leaves `spec.maxProcesses`.
[[nodiscard]] long userProcessCount();

void setProgram(QProcess& process, const std::filesystem::path& program, const std::vector<std::string>& args);

}  // namespace od::infra::sandbox::detail
