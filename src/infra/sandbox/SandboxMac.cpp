// macOS: sandbox-exec with a generated profile (spec 11.3). sandbox-exec is deprecated but still shipped and
// working; ADR-0009 tracks the alternatives.
#include <stdexcept>

#include <QFile>
#include <QProcess>
#include <QTemporaryDir>

#include "PosixConfinement.hpp"

namespace od::infra::sandbox {
namespace {

constexpr const char* kSandboxExec = "/usr/bin/sandbox-exec";

// SBPL string literal.
std::string quoted(const std::string& s) {
  std::string out = "\"";
  for (char c : s) {
    if (c == '"' || c == '\\') {
      out += '\\';
    }
    out += c;
  }
  return out + "\"";
}

class MacConfinement final : public detail::PosixConfinement {
 public:
  MacConfinement(QProcess& process, const SandboxSpec& spec) : PosixConfinement(process, spec) {}
  QTemporaryDir tmp;  // private TMPDIR, removed after the run
};

class SandboxExec final : public ISandbox {
 public:
  [[nodiscard]] std::string name() const override { return "sandbox-exec"; }
  [[nodiscard]] bool available() const override { return QFile::exists(QString::fromLatin1(kSandboxExec)); }

  std::unique_ptr<Confinement> prepare(QProcess& process, const SandboxSpec& spec, const std::filesystem::path& program,
                                       const std::vector<std::string>& args) override {
    auto confinement = std::make_unique<MacConfinement>(process, spec);
    if (!confinement->tmp.isValid()) {
      throw std::runtime_error("cannot create a temporary directory");
    }
    // Profiles match real paths: /tmp and /var live under /private.
    const std::string ws = std::filesystem::weakly_canonical(spec.workspace).string();
    const std::string tmp = std::filesystem::weakly_canonical(confinement->tmp.path().toStdString()).string();
    const std::string progDir = std::filesystem::weakly_canonical(program.parent_path()).string();

    std::string profile = R"((version 1)
(deny default)
(allow process-fork process-exec)
(allow signal (target same-sandbox))
(allow sysctl-read)
(allow mach-lookup)
(allow ipc-posix-shm)
(allow file-read-metadata)
(allow file-read*
  (literal "/") (subpath "/usr") (subpath "/bin") (subpath "/sbin") (subpath "/System") (subpath "/Library")
  (subpath "/private/etc") (subpath "/private/var/db") (subpath "/dev") (subpath "/opt/homebrew")
  (subpath "/Applications/Xcode.app") (subpath "/Library/Developer"))
(allow file-write* (literal "/dev/null") (literal "/dev/tty") (literal "/dev/dtracehelper"))
)";
    profile += "(allow file-read* (subpath " + quoted(ws) + ") (subpath " + quoted(tmp) + ") (subpath " +
               quoted(progDir) + "))\n";
    for (const auto& extra : spec.readOnlyPaths) {
      profile += "(allow file-read* (subpath " + quoted(std::filesystem::weakly_canonical(extra).string()) + "))\n";
    }
    profile += "(allow file-write* (subpath " + quoted(tmp) + ")";
    if (spec.writableWorkspace) {
      profile += " (subpath " + quoted(ws) + ")";
    }
    profile += ")\n";
    if (spec.network) {
      profile += "(allow network*)\n";
    }

    auto env = process.processEnvironment();
    env.insert(QStringLiteral("HOME"), QString::fromStdString(ws));
    env.insert(QStringLiteral("TMPDIR"), QString::fromStdString(tmp));
    process.setProcessEnvironment(env);

    std::vector<std::string> a{"-p", profile, program.string()};
    a.insert(a.end(), args.begin(), args.end());
    detail::setProgram(process, kSandboxExec, a);
    return confinement;
  }
};

}  // namespace

std::unique_ptr<ISandbox> makePlatformSandbox() {
  return std::make_unique<SandboxExec>();
}

}  // namespace od::infra::sandbox
