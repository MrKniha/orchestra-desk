#include "od/infra/sandbox/Sandbox.hpp"

#include <QElapsedTimer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>

namespace od::infra::sandbox {
namespace fs = std::filesystem;

std::map<std::string, std::string> filteredEnvironment(const std::map<std::string, std::string>& extra) {
  static const char* const kKeep[] = {
      "PATH",
      "LANG",
      "LC_ALL",
      "LC_CTYPE",
      "TZ",
#ifdef Q_OS_WIN
      "SystemRoot",
      "SystemDrive",
      "windir",
      "ComSpec",
      "PATHEXT",
      "NUMBER_OF_PROCESSORS",
      "PROCESSOR_ARCHITECTURE",
      // CreateProcess fails with ERROR_ENVVAR_NOT_FOUND for app containers when these are missing.
      "TEMP",
      "TMP",
      "USERPROFILE",
      "LOCALAPPDATA",
      "APPDATA",
      "HOMEDRIVE",
      "HOMEPATH",
      "USERNAME",
#endif
  };
  const auto sys = QProcessEnvironment::systemEnvironment();
  std::map<std::string, std::string> env;
  for (const char* key : kKeep) {
    const QString k = QString::fromLatin1(key);
    if (sys.contains(k)) {
      env[key] = sys.value(k).toStdString();
    }
  }
  for (const auto& [k, v] : extra) {
    env[k] = v;
  }
  return env;
}

namespace {

fs::path resolveProgram(const std::string& program, const fs::path& workspace) {
  const fs::path p(std::u8string_view(reinterpret_cast<const char8_t*>(program.data()), program.size()));
  if (p.is_absolute()) {
    return p;
  }
  if (p.has_parent_path()) {  // "./tool" or "bin/tool": relative to the workspace
    return workspace / p;
  }
  const QString found = QStandardPaths::findExecutable(QString::fromStdString(program));
  return found.isEmpty() ? fs::path() : fs::path(found.toStdU16String());
}

void append(std::string& out, const QByteArray& chunk, std::size_t max, bool& truncated) {
  const std::size_t room = out.size() < max ? max - out.size() : 0;
  const auto n = static_cast<std::size_t>(chunk.size());
  out.append(chunk.constData(), std::min(room, n));
  truncated = truncated || n > room;
}

}  // namespace

RunResult run(ISandbox& sandbox, const SandboxSpec& spec, const std::string& program,
              const std::vector<std::string>& args, const RunOptions& options) {
  RunResult r;
  if (!sandbox.available()) {
    r.error = "sandbox '" + sandbox.name() + "' is not available on this system";
    return r;
  }
  const fs::path exe = resolveProgram(program, spec.workspace);
  if (exe.empty()) {
    r.error = "program not found: " + program;
    return r;
  }

  QProcess process;
  QProcessEnvironment env;
  for (const auto& [k, v] : filteredEnvironment(options.extraEnv)) {
    env.insert(QString::fromStdString(k), QString::fromStdString(v));
  }
  process.setProcessEnvironment(env);
  process.setWorkingDirectory(QString::fromStdU16String(spec.workspace.u16string()));
  std::unique_ptr<Confinement> confinement;
  try {
    confinement = sandbox.prepare(process, spec, exe, args);
  } catch (const std::exception& e) {
    r.error = std::string("sandbox setup failed: ") + e.what();
    return r;
  }
  process.start();
  if (!process.waitForStarted(10000)) {
    r.error = "failed to start: " + process.errorString().toStdString();
    return r;
  }
  r.started = true;
  confinement->started(process.processId());
  process.closeWriteChannel();

  QElapsedTimer clock;
  clock.start();
  qint64 killedAt = -1;
  while (process.state() != QProcess::NotRunning) {
    process.waitForFinished(50);
    append(r.out, process.readAllStandardOutput(), options.maxOutputBytes, r.truncated);
    append(r.err, process.readAllStandardError(), options.maxOutputBytes, r.truncated);
    if (killedAt < 0) {
      const bool cancel = options.cancel != nullptr && options.cancel->load();
      const bool late = clock.elapsed() > options.timeout.count();
      if (cancel || late) {
        r.cancelled = cancel;
        r.timedOut = !cancel;
        confinement->killTree(false);
        killedAt = clock.elapsed();
      }
    } else if (clock.elapsed() - killedAt > 500) {
      confinement->killTree(true);
      if (clock.elapsed() - killedAt > 5000) {
        process.kill();
        process.waitForFinished(1000);
        break;
      }
    }
  }
  append(r.out, process.readAllStandardOutput(), options.maxOutputBytes, r.truncated);
  append(r.err, process.readAllStandardError(), options.maxOutputBytes, r.truncated);
  confinement->killTree(true);  // leftovers that outlived the main process
  r.crashed = process.exitStatus() == QProcess::CrashExit;
  r.exitCode = process.exitCode();
  if (r.timedOut) {
    r.error = "timed out";
  } else if (r.cancelled) {
    r.error = "cancelled";
  }
  return r;
}

}  // namespace od::infra::sandbox
