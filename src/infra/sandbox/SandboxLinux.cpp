// Linux: bubblewrap (spec 11.3). Without a working bwrap the sandbox reports itself unavailable and commands are
// refused (ADR-0009).
#include <mutex>

#include <QProcess>
#include <QStandardPaths>

#include "PosixConfinement.hpp"

namespace od::infra::sandbox {
namespace {

QString bwrapPath() {
  return QStandardPaths::findExecutable(QStringLiteral("bwrap"));
}

// bwrap can be installed and still fail (e.g. user namespaces disabled), so try it once.
bool bwrapWorks() {
  static std::once_flag once;
  static bool works = false;
  std::call_once(once, [] {
    const QString bwrap = bwrapPath();
    if (bwrap.isEmpty()) {
      return;
    }
    QProcess p;
    p.start(bwrap, {QStringLiteral("--unshare-all"), QStringLiteral("--die-with-parent"), QStringLiteral("--ro-bind"),
                    QStringLiteral("/"), QStringLiteral("/"), QStringLiteral("true")});
    works = p.waitForFinished(5000) && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
  });
  return works;
}

class Bubblewrap final : public ISandbox {
 public:
  [[nodiscard]] std::string name() const override { return "bubblewrap"; }
  [[nodiscard]] bool available() const override { return bwrapWorks(); }

  std::unique_ptr<Confinement> prepare(QProcess& process, const SandboxSpec& spec, const std::filesystem::path& program,
                                       const std::vector<std::string>& args) override {
    const std::string ws = spec.workspace.string();
    std::vector<std::string> a{"--die-with-parent", "--new-session", "--unshare-all", "--cap-drop", "ALL"};
    if (spec.network) {
      a.emplace_back("--share-net");
    }
    // System locations read-only, a private /tmp, /proc and /dev of the new namespaces, and the workspace.
    for (const char* dir : {"/usr", "/bin", "/sbin", "/lib", "/lib64", "/lib32", "/etc", "/opt"}) {
      a.insert(a.end(), {"--ro-bind-try", dir, dir});
    }
    a.insert(a.end(), {"--proc", "/proc", "--dev", "/dev", "--tmpfs", "/tmp"});
    // A program outside those locations (e.g. a build output) must be visible too, read-only.
    const std::string progDir = program.parent_path().string();
    if (progDir != ws && progDir.rfind(ws + "/", 0) != 0) {
      a.insert(a.end(), {"--ro-bind-try", progDir, progDir});
    }
    for (const auto& extra : spec.readOnlyPaths) {
      const std::string dir = extra.string();
      a.insert(a.end(), {"--ro-bind-try", dir, dir});
    }
    // Last, so it wins over any parent directory bound above.
    a.insert(a.end(), {spec.writableWorkspace ? "--bind" : "--ro-bind", ws, ws});
    a.insert(a.end(), {"--chdir", ws, "--setenv", "HOME", ws, "--setenv", "TMPDIR", "/tmp", "--"});
    a.push_back(program.string());
    a.insert(a.end(), args.begin(), args.end());
    detail::setProgram(process, bwrapPath().toStdString(), a);
    return std::make_unique<detail::PosixConfinement>(process, spec);
  }
};

}  // namespace

std::unique_ptr<ISandbox> makePlatformSandbox() {
  return std::make_unique<Bubblewrap>();
}

}  // namespace od::infra::sandbox
