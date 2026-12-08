#include "PosixConfinement.hpp"

#include <vector>

#include <signal.h>
#include <unistd.h>

#include <QProcess>
#include <QStringList>

#ifdef Q_OS_MACOS
#include <libproc.h>
#else
#include <QDir>
#include <QFileInfo>
#endif

namespace od::infra::sandbox::detail {

long userProcessCount() {
#ifdef Q_OS_MACOS
  // Without a buffer proc_listpids returns a size hint for all processes, so list them for real.
  const int hint = proc_listpids(PROC_UID_ONLY, getuid(), nullptr, 0);
  if (hint <= 0) {
    return 0;
  }
  std::vector<pid_t> pids(static_cast<std::size_t>(hint) / sizeof(pid_t) + 16);
  const int bytes = proc_listpids(PROC_UID_ONLY, getuid(), pids.data(), static_cast<int>(pids.size() * sizeof(pid_t)));
  long n = 0;
  for (int i = 0; i < bytes / static_cast<int>(sizeof(pid_t)); ++i) {
    n += pids[static_cast<std::size_t>(i)] != 0 ? 1 : 0;
  }
  return n;
#else
  long n = 0;
  const auto uid = getuid();
  for (const QFileInfo& fi : QDir(QStringLiteral("/proc")).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
    bool numeric = false;
    fi.fileName().toLong(&numeric);
    if (numeric && fi.ownerId() == uid) {
      ++n;
    }
  }
  return n;
#endif
}

PosixConfinement::PosixConfinement(QProcess& process, const SandboxSpec& spec) {
  const auto cpu = static_cast<rlim_t>(spec.cpuTime.count());
  const auto mem = static_cast<rlim_t>(spec.memoryBytes);
  const auto files = static_cast<rlim_t>(spec.maxFileBytes);
  // RLIMIT_NPROC counts every process of the user, so leave room for the ones that already exist.
  const auto nproc = static_cast<rlim_t>(userProcessCount() + spec.maxProcesses);
  // Runs in the child between fork and exec: only async-signal-safe calls.
  process.setChildProcessModifier([cpu, mem, files, nproc] {
    ::setsid();
    const rlimit c{cpu, cpu + 5};
    ::setrlimit(RLIMIT_CPU, &c);
    const rlimit m{mem, mem};
#ifdef Q_OS_MACOS
    ::setrlimit(RLIMIT_DATA, &m);  // macOS does not enforce RLIMIT_AS
#else
    ::setrlimit(RLIMIT_AS, &m);
#endif
    const rlimit f{files, files};
    ::setrlimit(RLIMIT_FSIZE, &f);
    const rlimit p{nproc, nproc};
    ::setrlimit(RLIMIT_NPROC, &p);
    const rlimit core{0, 0};
    ::setrlimit(RLIMIT_CORE, &core);
  });
}

void PosixConfinement::started(std::int64_t pid) {
  pgid_ = pid;  // setsid made the child the leader of a new group with its own pid
}

void PosixConfinement::killTree(bool force) {
  const auto pgid = pgid_.load();
  if (pgid > 0) {
    ::kill(-static_cast<pid_t>(pgid), force ? SIGKILL : SIGTERM);
  }
}

void setProgram(QProcess& process, const std::filesystem::path& program, const std::vector<std::string>& args) {
  process.setProgram(QString::fromStdString(program.string()));
  QStringList list;
  for (const auto& a : args) {
    list << QString::fromStdString(a);
  }
  process.setArguments(list);
}

}  // namespace od::infra::sandbox::detail

namespace od::infra::sandbox {

namespace {

class Unconfined final : public ISandbox {
 public:
  [[nodiscard]] std::string name() const override { return "none"; }
  [[nodiscard]] bool available() const override { return true; }
  [[nodiscard]] bool confines() const override { return false; }
  std::unique_ptr<Confinement> prepare(QProcess& process, const SandboxSpec& spec, const std::filesystem::path& program,
                                       const std::vector<std::string>& args) override {
    detail::setProgram(process, program, args);
    return std::make_unique<detail::PosixConfinement>(process, spec);
  }
};

}  // namespace

std::unique_ptr<ISandbox> makeUnconfined() {
  return std::make_unique<Unconfined>();
}

}  // namespace od::infra::sandbox
