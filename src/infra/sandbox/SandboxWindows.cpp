// Windows: AppContainer (no access outside granted paths, no network without a capability, loopback blocked)
// plus a Job Object (memory, CPU time, process count, kill-on-close) (spec 11.3, ADR-0009).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <mutex>
#include <stdexcept>

#include <aclapi.h>
#include <sddl.h>
#include <userenv.h>
#include <windows.h>

#include <QProcess>
#include <QStringList>

#include "od/infra/sandbox/Sandbox.hpp"

namespace od::infra::sandbox {
namespace {

constexpr wchar_t kContainerName[] = L"OrchestraDesk.Sandbox";

std::runtime_error winError(const char* what, DWORD code) {
  return std::runtime_error(std::string(what) + " failed (Windows error " + std::to_string(code) + ")");
}

// The app's AppContainer SID, created on first use and kept for the process lifetime.
PSID containerSid() {
  static std::once_flag once;
  static PSID sid = nullptr;
  std::call_once(once, [] {
    HRESULT hr = CreateAppContainerProfile(kContainerName, L"Orchestra Desk sandbox",
                                           L"Runs commands started by Orchestra Desk agents", nullptr, 0, &sid);
    if (hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)) {
      hr = DeriveAppContainerSidFromAppContainerName(kContainerName, &sid);
    }
    if (FAILED(hr)) {
      sid = nullptr;
    }
  });
  return sid;
}

// Adds (or replaces) an inheritable ACE for `sid` on `path`.
DWORD grant(const std::wstring& path, PSID sid, DWORD mask) {
  PACL oldDacl = nullptr;
  PSECURITY_DESCRIPTOR sd = nullptr;
  DWORD rc = GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &oldDacl,
                                   nullptr, &sd);
  if (rc != ERROR_SUCCESS) {
    return rc;
  }
  EXPLICIT_ACCESS_W ea{};
  ea.grfAccessPermissions = mask;
  ea.grfAccessMode = SET_ACCESS;
  ea.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
  ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
  ea.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
  ea.Trustee.ptstrName = static_cast<LPWSTR>(sid);
  PACL newDacl = nullptr;
  rc = SetEntriesInAclW(1, &ea, oldDacl, &newDacl);
  if (rc == ERROR_SUCCESS) {
    rc = SetNamedSecurityInfoW(const_cast<LPWSTR>(path.c_str()), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr,
                               nullptr, newDacl, nullptr);
  }
  LocalFree(newDacl);
  LocalFree(sd);
  return rc;
}

class WinConfinement final : public Confinement {
 public:
  WinConfinement(const SandboxSpec& spec, PSID appContainer, bool network) {
    job_ = CreateJobObjectW(nullptr, nullptr);
    if (job_ == nullptr) {
      throw winError("CreateJobObject", GetLastError());
    }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS |
                                          JOB_OBJECT_LIMIT_PROCESS_MEMORY | JOB_OBJECT_LIMIT_JOB_TIME |
                                          JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
    li.BasicLimitInformation.ActiveProcessLimit = static_cast<DWORD>(spec.maxProcesses);
    li.BasicLimitInformation.PerJobUserTimeLimit.QuadPart = static_cast<LONGLONG>(spec.cpuTime.count()) * 10'000'000;
    li.ProcessMemoryLimit = static_cast<SIZE_T>(spec.memoryBytes);
    if (!SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &li, sizeof li)) {
      throw winError("SetInformationJobObject", GetLastError());
    }

    const DWORD count = appContainer != nullptr ? 2 : 1;
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, count, 0, &size);
    attrBuffer_.resize(size);
    attrs_ = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuffer_.data());
    if (!InitializeProcThreadAttributeList(attrs_, count, 0, &size)) {
      throw winError("InitializeProcThreadAttributeList", GetLastError());
    }
    // The process starts inside the job, so nothing it spawns can escape before assignment.
    if (!UpdateProcThreadAttribute(attrs_, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &job_, sizeof job_, nullptr, nullptr)) {
      throw winError("UpdateProcThreadAttribute(job)", GetLastError());
    }
    if (appContainer != nullptr) {
      if (network) {
        DWORD sidSize = SECURITY_MAX_SID_SIZE;
        internetSid_.resize(sidSize);
        if (!CreateWellKnownSid(WinCapabilityInternetClientSid, nullptr, internetSid_.data(), &sidSize)) {
          throw winError("CreateWellKnownSid", GetLastError());
        }
        capability_.Sid = internetSid_.data();
        capability_.Attributes = SE_GROUP_ENABLED;
      }
      caps_.AppContainerSid = appContainer;
      caps_.Capabilities = network ? &capability_ : nullptr;
      caps_.CapabilityCount = network ? 1 : 0;
      if (!UpdateProcThreadAttribute(attrs_, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, &caps_, sizeof caps_,
                                     nullptr, nullptr)) {
        throw winError("UpdateProcThreadAttribute(capabilities)", GetLastError());
      }
    }
  }

  ~WinConfinement() override {
    if (attrs_ != nullptr) {
      DeleteProcThreadAttributeList(attrs_);
    }
    CloseHandle(job_);  // kill-on-close ends anything still running
  }

  WinConfinement(const WinConfinement&) = delete;
  WinConfinement& operator=(const WinConfinement&) = delete;

  void install(QProcess& process) {
    process.setCreateProcessArgumentsModifier([this](QProcess::CreateProcessArguments* a) {
      startup_.StartupInfo = *a->startupInfo;
      startup_.StartupInfo.cb = sizeof(STARTUPINFOEXW);
      startup_.lpAttributeList = attrs_;
      a->startupInfo = &startup_.StartupInfo;
      a->flags |= EXTENDED_STARTUPINFO_PRESENT;
    });
  }

  void started(std::int64_t) override {}
  void killTree(bool) override { TerminateJobObject(job_, 1); }

 private:
  HANDLE job_ = nullptr;
  std::vector<char> attrBuffer_;
  LPPROC_THREAD_ATTRIBUTE_LIST attrs_ = nullptr;
  std::vector<BYTE> internetSid_;
  SID_AND_ATTRIBUTES capability_{};
  SECURITY_CAPABILITIES caps_{};
  STARTUPINFOEXW startup_{};
};

void setProgram(QProcess& process, const std::filesystem::path& program, const std::vector<std::string>& args) {
  process.setProgram(QString::fromStdWString(program.wstring()));
  QStringList list;
  for (const auto& a : args) {
    list << QString::fromStdString(a);
  }
  process.setArguments(list);
}

class AppContainer final : public ISandbox {
 public:
  [[nodiscard]] std::string name() const override { return "appcontainer"; }
  [[nodiscard]] bool available() const override { return containerSid() != nullptr; }

  std::unique_ptr<Confinement> prepare(QProcess& process, const SandboxSpec& spec, const std::filesystem::path& program,
                                       const std::vector<std::string>& args) override {
    PSID sid = containerSid();
    const DWORD readMask = FILE_GENERIC_READ | FILE_GENERIC_EXECUTE;
    const DWORD writeMask = readMask | FILE_GENERIC_WRITE | DELETE;
    // SET_ACCESS replaces the container's ACE, so a read-only run also revokes an earlier write grant.
    const DWORD rc = grant(spec.workspace.wstring(), sid, spec.writableWorkspace ? writeMask : readMask);
    if (rc != ERROR_SUCCESS) {
      throw winError("granting the workspace to the sandbox", rc);
    }
    // System folders are readable by all app containers already; this covers programs elsewhere. Failure is
    // fine: then the program simply cannot start.
    grant(program.parent_path().wstring(), sid, readMask);
    for (const auto& extra : spec.readOnlyPaths) {
      grant(extra.wstring(), sid, readMask);
    }

    LPWSTR sidText = nullptr;
    PWSTR folder = nullptr;
    if (ConvertSidToStringSidW(sid, &sidText) && SUCCEEDED(GetAppContainerFolderPath(sidText, &folder))) {
      auto env = process.processEnvironment();
      env.insert(QStringLiteral("TEMP"), QString::fromWCharArray(folder));
      env.insert(QStringLiteral("TMP"), QString::fromWCharArray(folder));
      env.insert(QStringLiteral("USERPROFILE"), QString::fromStdWString(spec.workspace.wstring()));
      process.setProcessEnvironment(env);
    }
    CoTaskMemFree(folder);
    LocalFree(sidText);

    auto confinement = std::make_unique<WinConfinement>(spec, sid, spec.network);
    confinement->install(process);
    setProgram(process, program, args);
    return confinement;
  }
};

class Unconfined final : public ISandbox {
 public:
  [[nodiscard]] std::string name() const override { return "none"; }
  [[nodiscard]] bool available() const override { return true; }
  [[nodiscard]] bool confines() const override { return false; }
  std::unique_ptr<Confinement> prepare(QProcess& process, const SandboxSpec& spec, const std::filesystem::path& program,
                                       const std::vector<std::string>& args) override {
    auto confinement = std::make_unique<WinConfinement>(spec, nullptr, true);
    confinement->install(process);
    setProgram(process, program, args);
    return confinement;
  }
};

}  // namespace

std::unique_ptr<ISandbox> makePlatformSandbox() {
  return std::make_unique<AppContainer>();
}

std::unique_ptr<ISandbox> makeUnconfined() {
  return std::make_unique<Unconfined>();
}

}  // namespace od::infra::sandbox
