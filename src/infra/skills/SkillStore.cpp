#include "od/infra/skills/SkillStore.hpp"

#include <fstream>
#include <random>
#include <stdexcept>

#include <zip.h>

#include <QDateTime>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>

#include "od/core/util/AtomicFile.hpp"

namespace od::infra::skills {
namespace {

namespace fs = std::filesystem;
using core::skills::SkillCheck;
using nlohmann::json;

fs::path u8(const std::string& s) {
  return fs::path(std::u8string(s.begin(), s.end()));
}

void copyTree(const fs::path& from, const fs::path& to) {
  fs::create_directories(to);
  for (fs::recursive_directory_iterator it(from), end; it != end; ++it) {
    const auto rel = it->path().lexically_relative(from);
    if (rel.begin() != rel.end() && rel.begin()->string() == ".git") {
      it.disable_recursion_pending();
      continue;
    }
    if (it->is_symlink()) {
      throw std::runtime_error(rel.generic_string() + ": symbolic links are not allowed in skills");
    }
    if (it->is_directory()) {
      fs::create_directories(to / rel);
    } else if (it->is_regular_file()) {
      fs::create_directories((to / rel).parent_path());
      fs::copy_file(it->path(), to / rel, fs::copy_options::overwrite_existing);
    }
  }
}

// A zip entry name that stays inside the target folder (zip-slip), as a relative path, or nothing.
std::optional<fs::path> safeEntry(std::string name) {
  std::replace(name.begin(), name.end(), '\\', '/');
  if (name.empty() || name[0] == '/' || name.find(':') != std::string::npos) {
    return std::nullopt;
  }
  fs::path rel;
  std::size_t start = 0;
  while (start <= name.size()) {
    const auto slash = name.find('/', start);
    const auto part = name.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
    if (part == "..") {
      return std::nullopt;
    }
    if (!part.empty() && part != ".") {
      rel /= u8(part);
    }
    if (slash == std::string::npos) {
      break;
    }
    start = slash + 1;
  }
  if (rel.empty()) {
    return std::nullopt;
  }
  return rel;
}

std::string runGit(const QStringList& args, const fs::path& cwd, const std::atomic<bool>* cancel, int& exitCode) {
  const auto git = QStandardPaths::findExecutable(QStringLiteral("git"));
  if (git.isEmpty()) {
    throw std::runtime_error("git is not installed (needed to import a skill from a git URL)");
  }
  QProcess p;
  auto env = QProcessEnvironment::systemEnvironment();
  env.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
  env.insert(QStringLiteral("GIT_ASKPASS"), QString());
  p.setProcessEnvironment(env);
  if (!cwd.empty()) {
    p.setWorkingDirectory(QString::fromStdU16String(cwd.u16string()));
  }
  p.start(git, args);
  if (!p.waitForStarted(10000)) {
    throw std::runtime_error("git did not start");
  }
  p.closeWriteChannel();
  QByteArray out;
  for (int waited = 0; p.state() != QProcess::NotRunning; waited += 100) {
    p.waitForFinished(100);
    out += p.readAll();
    if ((cancel != nullptr && cancel->load()) || waited > 300000) {
      p.kill();
      p.waitForFinished(2000);
      throw std::runtime_error(cancel != nullptr && cancel->load() ? "cancelled" : "git timed out");
    }
  }
  out += p.readAll();
  exitCode = p.exitStatus() == QProcess::NormalExit ? p.exitCode() : -1;
  return out.toStdString();
}

QStringList safeGitConfig(const fs::path& noHooks) {
  // No hooks, no external transports, no symlinks, no fsmonitor commands from config (spec 7.2: no hooks run).
  return {QStringLiteral("-c"), QStringLiteral("core.hooksPath=") + QString::fromStdU16String(noHooks.u16string()),
          QStringLiteral("-c"), QStringLiteral("protocol.ext.allow=never"),
          QStringLiteral("-c"), QStringLiteral("core.symlinks=false"),
          QStringLiteral("-c"), QStringLiteral("core.fsmonitor=false"),
          QStringLiteral("-c"), QStringLiteral("submodule.recurse=false")};
}

json originJson(const SkillOrigin& o) {
  return {{"kind", o.kind}, {"source", o.source}, {"commit", o.commit}};
}
SkillOrigin originFrom(const json& j) {
  return {j.value("kind", std::string()), j.value("source", std::string()), j.value("commit", std::string())};
}

}  // namespace

SkillStore::SkillStore(fs::path root, ImportLimits limits) : root_(std::move(root)), limits_(limits) {
  std::error_code ec;
  fs::remove_all(root_ / ".staging", ec);  // leftovers of imports that were never confirmed
  fs::create_directories(root_ / ".staging", ec);
  load();
}

void SkillStore::load() {
  std::ifstream in(root_ / "index.json", std::ios::binary);
  if (!in) {
    return;
  }
  const auto j = json::parse(in, nullptr, false);
  if (!j.is_object()) {
    return;
  }
  for (const auto& [name, e] : j.items()) {
    Entry entry;
    entry.active = e.value("active", std::string());
    entry.enabled = e.value("enabled", false);
    entry.changed = e.value("changed", false);
    const auto versions = e.value("versions", json::object());  // items() must not outlive it
    for (const auto& [ver, v] : versions.items()) {
      InstalledVersion iv;
      iv.version = ver;
      iv.hash = v.value("hash", std::string());
      iv.origin = originFrom(v.value("origin", json::object()));
      iv.foreign = v.value("foreign", true);
      iv.installedAtMs = v.value("installedAtMs", std::int64_t{0});
      for (const auto& s : v.value("approvedScripts", json::array())) {
        iv.approvedScripts.insert(s.get<std::string>());
      }
      entry.versions[ver] = std::move(iv);
    }
    readManifest(name, entry);
    index_[name] = std::move(entry);
  }
}

void SkillStore::readManifest(const std::string& name, Entry& e) const {
  std::ifstream in(root_ / u8(name) / u8(e.active) / "SKILL.md", std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  e.manifest = core::skills::parseSkillMd(text).manifest;
}

void SkillStore::save() const {
  json j = json::object();
  for (const auto& [name, e] : index_) {
    json versions = json::object();
    for (const auto& [ver, v] : e.versions) {
      versions[ver] = {{"hash", v.hash},
                       {"origin", originJson(v.origin)},
                       {"foreign", v.foreign},
                       {"installedAtMs", v.installedAtMs},
                       {"approvedScripts", v.approvedScripts}};
    }
    j[name] = {{"active", e.active}, {"enabled", e.enabled}, {"changed", e.changed}, {"versions", versions}};
  }
  core::util::writeFileAtomic(root_ / "index.json", j.dump(2));
}

fs::path SkillStore::newStagingDir() {
  static thread_local std::mt19937_64 rng{std::random_device{}()};
  auto dir = root_ / ".staging" / std::to_string(rng());
  fs::create_directories(dir);
  return dir;
}

StagedSkill SkillStore::finishStaging(fs::path dir, SkillOrigin origin, bool foreign) {
  // Archives often wrap the skill in one top-level folder.
  if (!fs::exists(dir / "SKILL.md")) {
    std::vector<fs::path> children;
    for (const auto& e : fs::directory_iterator(dir)) {
      children.push_back(e.path());
    }
    if (children.size() == 1 && fs::is_directory(children[0]) && fs::exists(children[0] / "SKILL.md")) {
      dir = children[0];
    }
  }
  StagedSkill s;
  s.dir = dir;
  s.origin = std::move(origin);
  s.foreign = foreign;
  s.check = core::skills::checkSkillDir(dir, limits_.files);
  if (s.check.ok()) {
    const auto& m = s.check.skill.manifest;
    const std::lock_guard lock(mutex_);
    if (const auto it = index_.find(m.name); it != index_.end()) {
      if (const auto v = it->second.versions.find(m.version);
          v != it->second.versions.end() && v->second.hash != s.check.contentHash) {
        s.conflicts.push_back("version " + m.version + " of " + m.name +
                              " is installed with different files; raise the version to install this one");
      }
    }
    std::vector<core::skills::SkillNode> nodes;
    for (const auto& [name, e] : index_) {
      if (name != m.name && !e.active.empty()) {
        nodes.push_back({name, e.active, e.enabled, e.manifest.requires_});
      }
    }
    nodes.push_back({m.name, m.version, true, m.requires_});
    for (auto& p : core::skills::checkDependencies(nodes)) {
      if (p.rfind(m.name + " ", 0) == 0 || p.find("cycle") != std::string::npos) {
        s.conflicts.push_back(std::move(p));
      }
    }
  }
  return s;
}

StagedSkill SkillStore::stageFolder(const fs::path& folder) {
  const auto dir = newStagingDir();
  try {
    copyTree(folder, dir);
  } catch (...) {
    std::error_code ec;
    fs::remove_all(dir, ec);
    throw;
  }
  // A folder the user picked on their own disk is theirs, not third-party.
  return finishStaging(dir, {"folder", folder.string(), {}}, false);
}

StagedSkill SkillStore::stageZip(const fs::path& zipPath) {
  std::error_code ec;
  const auto size = fs::file_size(zipPath, ec);
  if (ec || size > limits_.maxZipBytes) {
    throw std::runtime_error(ec ? "cannot read " + zipPath.string() : "the ZIP file is too large");
  }
  int err = 0;
  zip_t* z = zip_open(zipPath.string().c_str(), ZIP_RDONLY, &err);
  if (z == nullptr) {
    throw std::runtime_error("not a valid ZIP file: " + zipPath.string());
  }
  const auto dir = newStagingDir();
  const auto fail = [&](const std::string& why) {
    zip_close(z);
    fs::remove_all(dir, ec);
    throw std::runtime_error(why);
  };
  const auto n = zip_get_num_entries(z, 0);
  if (n < 0 || static_cast<std::uint64_t>(n) > limits_.maxZipEntries) {
    fail("the ZIP file has too many entries");
  }
  std::uint64_t total = 0;
  for (zip_int64_t i = 0; i < n; ++i) {
    zip_stat_t st;
    if (zip_stat_index(z, static_cast<zip_uint64_t>(i), 0, &st) != 0) {
      fail("cannot read ZIP entry " + std::to_string(i));
    }
    const std::string name = st.name;
    const auto rel = safeEntry(name);
    if (!rel) {
      fail("unsafe path in the ZIP file: " + name);
    }
    zip_uint8_t os = 0;
    zip_uint32_t attrs = 0;
    if (zip_file_get_external_attributes(z, static_cast<zip_uint64_t>(i), 0, &os, &attrs) == 0 &&
        os == ZIP_OPSYS_UNIX && ((attrs >> 16) & 0170000) == 0120000) {
      fail("symbolic link in the ZIP file: " + name);
    }
    if (!name.empty() && (name.back() == '/' || name.back() == '\\')) {
      fs::create_directories(dir / *rel);
      continue;
    }
    total += st.size;
    if (total > limits_.maxUnpackedBytes) {
      fail("the ZIP file unpacks to more than " + std::to_string(limits_.maxUnpackedBytes / (1024 * 1024)) + " MiB");
    }
    fs::create_directories((dir / *rel).parent_path());
    zip_file_t* f = zip_fopen_index(z, static_cast<zip_uint64_t>(i), 0);
    if (f == nullptr) {
      fail("cannot open ZIP entry " + name);
    }
    std::ofstream out(dir / *rel, std::ios::binary);
    char buf[64 * 1024];
    std::uint64_t written = 0;
    for (;;) {
      const auto got = zip_fread(f, buf, sizeof buf);
      if (got < 0) {
        zip_fclose(f);
        fail("corrupt ZIP entry " + name);
      }
      if (got == 0) {
        break;
      }
      written += static_cast<std::uint64_t>(got);
      if (written > st.size) {  // the header lied (zip bomb)
        zip_fclose(f);
        fail("ZIP entry larger than declared: " + name);
      }
      out.write(buf, static_cast<std::streamsize>(got));
    }
    zip_fclose(f);
#if !defined(_WIN32)
    if (os == ZIP_OPSYS_UNIX && ((attrs >> 16) & 0100) != 0) {
      fs::permissions(dir / *rel, fs::perms::owner_exec, fs::perm_options::add, ec);
    }
#endif
  }
  zip_close(z);
  return finishStaging(dir, {"zip", zipPath.string(), {}}, true);
}

StagedSkill SkillStore::stageGit(const std::string& url, const std::string& ref, const std::atomic<bool>* cancel) {
  if (url.empty() || url[0] == '-' || url.find("ext::") == 0) {
    throw std::runtime_error("not a git URL: " + url);
  }
  if (!ref.empty() && ref[0] == '-') {
    throw std::runtime_error("not a git ref: " + ref);
  }
  const auto dir = newStagingDir();
  const auto repo = dir / "repo";
  const auto noHooks = dir / "no-hooks";
  std::error_code ec;
  const auto fail = [&](const std::string& why) {
    fs::remove_all(dir, ec);
    throw std::runtime_error(why);
  };
  try {
    int code = 0;
    auto args = safeGitConfig(noHooks);
    args << QStringLiteral("clone") << QStringLiteral("--no-checkout") << QStringLiteral("--template=")
         << QStringLiteral("--") << QString::fromStdString(url) << QString::fromStdU16String(repo.u16string());
    auto out = runGit(args, {}, cancel, code);
    if (code != 0) {
      fail("git clone failed: " + out.substr(0, 500));
    }
    args = safeGitConfig(noHooks);
    args << QStringLiteral("checkout") << QStringLiteral("--detach") << QStringLiteral("--quiet")
         << QString::fromStdString(ref.empty() ? std::string("HEAD") : ref) << QStringLiteral("--");
    out = runGit(args, repo, cancel, code);
    if (code != 0) {
      fail("git checkout " + ref + " failed: " + out.substr(0, 500));
    }
    args = safeGitConfig(noHooks);
    args << QStringLiteral("rev-parse") << QStringLiteral("HEAD");
    out = runGit(args, repo, cancel, code);
    if (code != 0) {
      fail("git rev-parse failed");
    }
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) {
      out.pop_back();
    }
    fs::remove_all(repo / ".git", ec);
    return finishStaging(repo, {"git", url + (ref.empty() ? "" : "#" + ref), out}, true);
  } catch (const std::runtime_error&) {
    fs::remove_all(dir, ec);
    throw;
  }
}

void SkillStore::discard(const StagedSkill& staged) {
  std::error_code ec;
  // Remove the whole staging folder, not only a nested skill folder inside it.
  auto dir = staged.dir;
  const auto staging = root_ / ".staging";
  while (dir.has_parent_path() && dir.parent_path() != staging && dir != dir.parent_path()) {
    dir = dir.parent_path();
  }
  if (dir.parent_path() == staging) {
    fs::remove_all(dir, ec);
  }
}

InstalledSkill SkillStore::install(const StagedSkill& staged) {
  if (!staged.check.ok()) {
    throw std::runtime_error("the skill is not valid: " + staged.check.allErrors().front());
  }
  for (const auto& c : staged.conflicts) {
    if (c.find("different files") != std::string::npos) {
      throw std::runtime_error(c);
    }
  }
  const auto& m = staged.check.skill.manifest;
  const auto target = root_ / u8(m.name) / u8(m.version);
  {
    std::error_code ec;
    if (!fs::exists(target)) {
      const auto tmp = root_ / u8(m.name) / u8("." + m.version + ".tmp");
      fs::remove_all(tmp, ec);
      copyTree(staged.dir, tmp);
      fs::rename(tmp, target);
    }
  }
  const std::lock_guard lock(mutex_);
  auto& e = index_[m.name];
  auto& v = e.versions[m.version];
  v.version = m.version;
  v.hash = staged.check.contentHash;
  v.origin = staged.origin;
  v.foreign = staged.foreign;
  v.installedAtMs = QDateTime::currentMSecsSinceEpoch();
  e.active = m.version;
  e.enabled = true;
  e.changed = false;
  e.manifest = m;
  save();
  return view(m.name, e);
}

InstalledSkill SkillStore::view(const std::string& name, const Entry& e) const {
  InstalledSkill s;
  s.name = name;
  s.activeVersion = e.active;
  s.enabled = e.enabled;
  s.changed = e.changed;
  s.versions = e.versions;
  s.dir = root_ / u8(name) / u8(e.active);
  s.manifest = e.manifest;
  s.description = e.manifest.description;
  return s;
}

std::vector<InstalledSkill> SkillStore::list() const {
  const std::lock_guard lock(mutex_);
  std::vector<InstalledSkill> out;
  for (const auto& [name, e] : index_) {
    out.push_back(view(name, e));
  }
  return out;
}

std::optional<InstalledSkill> SkillStore::find(const std::string& name) const {
  const std::lock_guard lock(mutex_);
  const auto it = index_.find(name);
  if (it == index_.end()) {
    return std::nullopt;
  }
  return view(name, it->second);
}

void SkillStore::setEnabled(const std::string& name, bool enabled) {
  const std::lock_guard lock(mutex_);
  if (auto it = index_.find(name); it != index_.end()) {
    it->second.enabled = enabled;
    save();
  }
}

void SkillStore::setActiveVersion(const std::string& name, const std::string& version) {
  const std::lock_guard lock(mutex_);
  auto it = index_.find(name);
  if (it == index_.end() || it->second.versions.count(version) == 0) {
    throw std::runtime_error("version " + version + " of " + name + " is not installed");
  }
  it->second.active = version;
  readManifest(name, it->second);
  it->second.changed = core::skills::hashSkillDir(root_ / u8(name) / u8(version)) != it->second.versions[version].hash;
  save();
}

void SkillStore::remove(const std::string& name, const std::string& version) {
  const std::lock_guard lock(mutex_);
  auto it = index_.find(name);
  if (it == index_.end()) {
    return;
  }
  std::error_code ec;
  if (version.empty() || it->second.versions.size() == 1) {
    fs::remove_all(root_ / u8(name), ec);
    index_.erase(it);
  } else {
    fs::remove_all(root_ / u8(name) / u8(version), ec);
    it->second.versions.erase(version);
    if (it->second.active == version) {
      it->second.active = it->second.versions.rbegin()->first;
      readManifest(name, it->second);
    }
  }
  save();
}

std::vector<std::string> SkillStore::verify() {
  const std::lock_guard lock(mutex_);
  std::vector<std::string> changed;
  for (auto& [name, e] : index_) {
    const auto it = e.versions.find(e.active);
    if (it == e.versions.end()) {
      continue;
    }
    e.changed = core::skills::hashSkillDir(root_ / u8(name) / u8(e.active)) != it->second.hash;
    if (e.changed) {
      changed.push_back(name);
    }
  }
  save();
  return changed;
}

void SkillStore::approveChanges(const std::string& name) {
  const std::lock_guard lock(mutex_);
  auto it = index_.find(name);
  if (it == index_.end()) {
    return;
  }
  auto& v = it->second.versions[it->second.active];
  v.hash = core::skills::hashSkillDir(root_ / u8(name) / u8(it->second.active));
  v.approvedScripts.clear();  // scripts may have changed: their first run asks again
  it->second.changed = false;
  readManifest(name, it->second);
  save();
}

bool SkillStore::scriptApproved(const std::string& name, const std::string& key) const {
  const std::lock_guard lock(mutex_);
  const auto it = index_.find(name);
  if (it == index_.end()) {
    return false;
  }
  const auto v = it->second.versions.find(it->second.active);
  return v != it->second.versions.end() && v->second.approvedScripts.count(key) != 0;
}

void SkillStore::approveScript(const std::string& name, const std::string& key) {
  const std::lock_guard lock(mutex_);
  auto it = index_.find(name);
  if (it == index_.end()) {
    return;
  }
  it->second.versions[it->second.active].approvedScripts.insert(key);
  save();
}

std::vector<std::string> SkillStore::dependencyProblems() const {
  std::vector<core::skills::SkillNode> nodes;
  for (const auto& s : list()) {
    nodes.push_back({s.name, s.activeVersion, s.enabled, s.manifest.requires_});
  }
  return core::skills::checkDependencies(nodes);
}

}  // namespace od::infra::skills
