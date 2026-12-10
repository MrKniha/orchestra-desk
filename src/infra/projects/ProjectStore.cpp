#include "od/infra/projects/ProjectStore.hpp"

#include <random>
#include <set>
#include <stdexcept>

#include <QCryptographicHash>
#include <QFile>
#include <QString>

#include "od/core/util/AtomicFile.hpp"
#include "od/infra/archive/Zip.hpp"
#include "od/infra/db/AppSchema.hpp"
#include "od/infra/db/Database.hpp"

namespace od::infra::projects {
namespace {

namespace fs = std::filesystem;
using core::projects::ProjectInfo;
using nlohmann::json;

fs::path u8(const std::string& s) {
  return fs::path(std::u8string(s.begin(), s.end()));
}

std::string u8string(const fs::path& p) {
  const auto s = p.generic_u8string();
  return {s.begin(), s.end()};
}

std::string hashFile(const fs::path& file) {
  QFile f(QString::fromStdU16String(file.u16string()));
  if (!f.open(QIODevice::ReadOnly)) {
    throw std::runtime_error("cannot read " + file.string());
  }
  QCryptographicHash h(QCryptographicHash::Sha256);
  h.addData(&f);
  return h.result().toHex().toStdString();
}

void writeMeta(db::Database& d, const ProjectInfo& p) {
  auto st = d.prepare("INSERT INTO meta(key, value) VALUES(?1, ?2) ON CONFLICT(key) DO UPDATE SET value = ?2");
  for (const auto& [k, v] : p.toMeta()) {
    st.bind(1, k).bind(2, v);
    st.run();
    st.reset();
  }
}

std::string randomSuffix() {
  std::random_device rd;
  return std::to_string(rd()) + std::to_string(rd());
}

// Regular files under `dir`, '/'-separated and relative to `base`. Symbolic links are refused (an export must not
// pull in files from outside the project).
void collect(const fs::path& base, const fs::path& dir, std::map<std::string, fs::path>& out) {
  std::error_code ec;
  if (!fs::is_directory(dir, ec)) {
    return;
  }
  for (fs::recursive_directory_iterator it(dir), end; it != end; ++it) {
    if (it->is_symlink()) {
      throw std::runtime_error("symbolic link in the project: " + it->path().string());
    }
    if (it->is_regular_file()) {
      out[u8string(it->path().lexically_relative(base))] = it->path();
    }
  }
}

}  // namespace

ProjectInfo readProjectMeta(const fs::path& dbPath) {
  auto d = db::Database::open(dbPath, {.readOnly = true});
  std::map<std::string, std::string> meta;
  auto st = d.prepare("SELECT key, value FROM meta");
  while (st.step()) {
    meta[st.text(0)] = st.text(1);
  }
  auto p = ProjectInfo::fromMeta(meta);
  p.dir = dbPath.parent_path();
  return p;
}

ProjectStore::ProjectStore(fs::path indexFile, fs::path root)
    : indexFile_(std::move(indexFile)), root_(std::move(root)) {
  load();
}

void ProjectStore::load() {
  const auto text = core::util::readFile(indexFile_);
  if (!text) {
    return;
  }
  const json index = json::parse(*text, nullptr, false);
  if (!index.is_array()) {
    problems_.push_back("projects.json is not readable; the project list starts empty");
    return;
  }
  for (const auto& e : index) {
    if (!e.is_object() || !e.contains("id") || !e["id"].is_string() || !e.contains("dir") || !e["dir"].is_string()) {
      continue;
    }
    const std::string id = e["id"].get<std::string>();
    const fs::path dir = u8(e["dir"].get<std::string>());
    if (id.empty() || dir.empty()) {
      continue;
    }
    std::error_code ec;
    if (!fs::exists(dir / "project.db", ec)) {
      problems_.push_back(id + ": folder " + dir.string() + " is missing");
      continue;
    }
    try {
      auto d = db::Database::open(dir / "project.db");
      db::migrate(d, db::projectMigrations());
      auto p = readProjectMeta(dir / "project.db");
      if (p.id != id) {
        problems_.push_back(id + ": " + dir.string() + " holds another project");
        continue;
      }
      projects_[id] = std::move(p);
    } catch (const std::exception& ex) {
      problems_.push_back(id + ": " + ex.what());
    }
  }
}

void ProjectStore::saveIndex() const {
  json index = json::array();
  for (const auto& [id, p] : projects_) {
    index.push_back({{"id", id}, {"dir", u8string(p.dir)}});
  }
  fs::create_directories(indexFile_.parent_path());
  core::util::writeFileAtomic(indexFile_, index.dump(2));
}

fs::path ProjectStore::uniqueDir(const std::string& name) const {
  const std::string slug = core::projects::slugify(name);
  std::error_code ec;
  for (int n = 1;; ++n) {
    const fs::path dir = root_ / (n == 1 ? slug : slug + "-" + std::to_string(n));
    if (!fs::exists(dir, ec)) {
      return dir;
    }
  }
}

ProjectInfo ProjectStore::create(const NewProject& r) {
  if (r.name.empty() || r.name.size() > 200) {
    throw std::runtime_error("a project needs a name of at most 200 characters");
  }
  if (!core::projects::isKnownTemplate(r.permissionTemplate)) {
    throw std::runtime_error("unknown permission template: " + r.permissionTemplate);
  }
  std::lock_guard guard(mutex_);
  if (projects_.contains(r.id)) {
    throw std::runtime_error("a project with this id already exists");
  }
  fs::path dir = r.dir.empty() ? uniqueDir(r.name) : r.dir;
  std::error_code ec;
  if (fs::exists(dir, ec) && (!fs::is_directory(dir, ec) || !fs::is_empty(dir, ec))) {
    throw std::runtime_error("the folder " + dir.string() + " is not empty");
  }
  ProjectInfo p;
  p.id = r.id;
  p.name = r.name;
  p.description = r.description;
  p.dir = dir;
  p.createdUs = r.nowUs;
  p.updatedUs = r.nowUs;
  p.permissionTemplate = r.permissionTemplate;
  p.rules = core::projects::templateRules(r.permissionTemplate);
  p.skills = r.skills;
  p.mcpServers = r.mcpServers;
  for (const auto& sub : {p.artifactsDir(), p.workspace(), p.skillsDir(), p.backupsDir(), p.exportsDir()}) {
    fs::create_directories(sub);
  }
  auto d = db::Database::open(p.dbPath());
  db::migrate(d, db::projectMigrations());
  writeMeta(d, p);
  projects_[p.id] = p;
  saveIndex();
  return p;
}

std::vector<ProjectInfo> ProjectStore::list() const {
  std::lock_guard guard(mutex_);
  std::vector<ProjectInfo> out;
  out.reserve(projects_.size());
  for (const auto& [id, p] : projects_) {
    out.push_back(p);
  }
  std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.updatedUs > b.updatedUs; });
  return out;
}

std::optional<ProjectInfo> ProjectStore::find(const std::string& id) const {
  std::lock_guard guard(mutex_);
  const auto it = projects_.find(id);
  return it == projects_.end() ? std::nullopt : std::optional(it->second);
}

ProjectInfo ProjectStore::update(ProjectInfo p, std::int64_t nowUs) {
  if (p.name.empty() || p.name.size() > 200) {
    throw std::runtime_error("a project needs a name of at most 200 characters");
  }
  std::lock_guard guard(mutex_);
  const auto it = projects_.find(p.id);
  if (it == projects_.end()) {
    throw std::runtime_error("no such project: " + p.id);
  }
  p.dir = it->second.dir;
  p.createdUs = it->second.createdUs;
  p.updatedUs = nowUs;
  auto d = db::Database::open(p.dbPath());
  writeMeta(d, p);
  it->second = p;
  saveIndex();
  return p;
}

fs::path ProjectStore::moveToTrash(const std::string& id) {
  std::lock_guard guard(mutex_);
  const auto it = projects_.find(id);
  if (it == projects_.end()) {
    throw std::runtime_error("no such project: " + id);
  }
  const fs::path dir = it->second.dir;
  QString trashed;
  fs::path where;
  if (QFile::moveToTrash(QString::fromStdU16String(dir.u16string()), &trashed)) {
    where = fs::path(trashed.toStdU16String());
  } else {
    // No OS trash (headless Linux, some file systems): keep it recoverable under <root>/.trash.
    where = root_ / ".trash" / (dir.filename().string() + "-" + randomSuffix());
    fs::create_directories(where.parent_path());
    fs::rename(dir, where);
  }
  projects_.erase(it);
  saveIndex();
  return where;
}

void ProjectStore::exportProject(const std::string& id, const fs::path& file, const ExportExtras& extras) {
  const auto project = find(id);
  if (!project) {
    throw std::runtime_error("no such project: " + id);
  }
  const fs::path staging = project->exportsDir() / (".export-" + randomSuffix());
  fs::create_directories(staging);
  std::error_code ec;
  const auto cleanup = [&] { fs::remove_all(staging, ec); };
  try {
    // A consistent copy, including what is still in the WAL.
    {
      auto live = db::Database::open(project->dbPath());
      auto st = live.prepare("VACUUM INTO ?1");
      st.bind(1, u8string(staging / "project.db"));
      st.run();
    }
    int schema = 0;
    {
      auto copy = db::Database::open(staging / "project.db");
      std::vector<std::pair<std::string, std::string>> servers;
      auto st = copy.prepare("SELECT name, config_json FROM project_mcp_servers");
      while (st.step()) {
        servers.emplace_back(st.text(0), st.text(1));
      }
      auto up = copy.prepare("UPDATE project_mcp_servers SET config_json = ?2 WHERE name = ?1");
      for (const auto& [name, config] : servers) {
        up.bind(1, name).bind(2, core::projects::stripSecrets(json::parse(config, nullptr, false)).dump());
        up.run();
        up.reset();
      }
      auto ins = copy.prepare(
          "INSERT INTO project_mcp_servers(name, source, config_json, enabled, trusted) VALUES(?1, 'export', ?2, 0, 0)"
          " ON CONFLICT(name) DO UPDATE SET config_json = ?2");
      for (const auto& [name, config] : extras.mcpServers) {
        ins.bind(1, name).bind(2, core::projects::stripSecrets(config).dump());
        ins.run();
        ins.reset();
      }
      auto sk = copy.prepare(
          "INSERT INTO project_skills(name, version, source, enabled, trusted) VALUES(?1, '', 'export', 0, 0)"
          " ON CONFLICT(name) DO NOTHING");
      for (const auto& [name, dir] : extras.skills) {
        sk.bind(1, name);
        sk.run();
        sk.reset();
      }
      schema = db::schemaVersion(copy);
      copy.exec("PRAGMA journal_mode=DELETE");  // one self-contained file
    }

    std::map<std::string, fs::path> files{{"project.db", staging / "project.db"}};
    collect(project->dir, project->artifactsDir(), files);
    collect(project->dir, project->skillsDir(), files);
    for (const auto& [name, dir] : extras.skills) {
      if (!core::projects::isSafeRelativePath(name) || name.find('/') != std::string::npos) {
        continue;
      }
      std::map<std::string, fs::path> skillFiles;
      collect(dir, dir, skillFiles);
      for (auto& [rel, path] : skillFiles) {
        files.emplace("skills/" + name + "/" + rel, path);
      }
    }
    core::projects::OdprojManifest m;
    m.schemaVersion = schema;
    m.projectId = project->id;
    m.name = project->name;
    m.appVersion = extras.appVersion;
    m.exportedUs = extras.nowUs;
    for (const auto& [rel, path] : files) {
      m.files[rel] = hashFile(path);
    }
    fs::create_directories(file.parent_path());
    archive::ZipWriter zip(file);
    zip.addBytes("manifest.json", m.toJson().dump(2));
    for (const auto& [rel, path] : files) {
      zip.addFile(rel, path);
    }
    zip.close();
  } catch (...) {
    cleanup();
    throw;
  }
  cleanup();
}

ProjectInfo ProjectStore::importProject(const fs::path& file, std::int64_t nowUs, const ImportLimits& limits) {
  fs::create_directories(root_);
  const fs::path staging = root_ / (".import-" + randomSuffix());
  fs::create_directories(staging);
  std::error_code ec;
  try {
    const auto unpacked =
        archive::unpackZip(file, staging, {limits.maxZipBytes, limits.maxUnpackedBytes, limits.maxEntries});
    const auto text = core::util::readFile(staging / "manifest.json");
    if (!text) {
      throw std::runtime_error("the file has no manifest.json");
    }
    const auto maxSchema = static_cast<int>(db::projectMigrations().size());
    const auto m = core::projects::parseManifest(*text, maxSchema);
    std::set<std::string> seen;
    for (const auto& rel : unpacked) {
      if (rel == "manifest.json") {
        continue;
      }
      const auto it = m.files.find(rel);
      if (it == m.files.end()) {
        throw std::runtime_error("file not listed in the manifest: " + rel);
      }
      if (hashFile(staging / u8(rel)) != it->second) {
        throw std::runtime_error("hash mismatch (the file was changed): " + rel);
      }
      seen.insert(rel);
    }
    for (const auto& [rel, hash] : m.files) {
      if (!seen.contains(rel)) {
        throw std::runtime_error("file listed in the manifest is missing: " + rel);
      }
    }
    {
      std::lock_guard guard(mutex_);
      if (projects_.contains(m.projectId)) {
        throw std::runtime_error("this project is already here; delete it before importing it again");
      }
    }
    ProjectInfo p;
    {
      auto d = db::Database::open(staging / "project.db");
      db::migrate(d, db::projectMigrations());
      std::map<std::string, std::string> meta;
      auto st = d.prepare("SELECT key, value FROM meta");
      while (st.step()) {
        meta[st.text(0)] = st.text(1);
      }
      p = ProjectInfo::fromMeta(meta);
      if (p.id != m.projectId) {
        throw std::runtime_error("the database belongs to another project than the manifest says");
      }
      // Spec 9.2: what came with the project runs only after the user approves it.
      d.exec("UPDATE project_skills SET enabled = 0, trusted = 0");
      d.exec("UPDATE project_mcp_servers SET enabled = 0, trusted = 0");
      d.exec("DELETE FROM permission_grants");
      p.skills.clear();
      p.mcpServers.clear();
      p.folders.clear();  // paths of the other computer
      p.updatedUs = nowUs;
      writeMeta(d, p);
      d.prepare("INSERT INTO meta(key, value) VALUES('imported_from', ?1) ON CONFLICT(key) DO UPDATE SET value = ?1")
          .bind(1, u8string(file.filename()))
          .run();
    }
    for (const auto& sub : {"artifacts", "workspace", "skills", "backups", "exports"}) {
      fs::create_directories(staging / sub);
    }
    fs::remove(staging / "manifest.json", ec);
    std::lock_guard guard(mutex_);
    if (projects_.contains(p.id)) {
      throw std::runtime_error("this project is already here; delete it before importing it again");
    }
    p.dir = uniqueDir(p.name);
    fs::rename(staging, p.dir);
    projects_[p.id] = p;
    saveIndex();
    return p;
  } catch (...) {
    fs::remove_all(staging, ec);
    throw;
  }
}

}  // namespace od::infra::projects
