#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "od/core/projects/Project.hpp"

namespace od::infra::projects {

struct NewProject {
  std::string id;
  std::string name;
  std::string description;
  std::filesystem::path dir;  // empty = <root>/<slug>; otherwise it must not exist yet or be empty
  std::string permissionTemplate = "standard";
  std::int64_t nowUs = 0;
  std::vector<std::string> skills;      // global skills the project starts with
  std::vector<std::string> mcpServers;  // global MCP servers the project starts with
};

// What goes into an export besides the project folder: the configs of the global MCP servers and the folders of the
// global skills the project uses, so the importer gets them (off and untrusted).
struct ExportExtras {
  std::map<std::string, nlohmann::json> mcpServers;     // name -> config (secrets are stripped on export)
  std::map<std::string, std::filesystem::path> skills;  // name -> folder of the active version
  std::string appVersion;
  std::int64_t nowUs = 0;
};

struct ImportLimits {
  std::uint64_t maxZipBytes = 2ULL * 1024U * 1024U * 1024U;
  std::uint64_t maxUnpackedBytes = 4ULL * 1024U * 1024U * 1024U;
  std::size_t maxEntries = 100000;
};

// Projects on disk (spec 9.1, 9.2): an index (<data>/projects.json, id -> folder) plus each project's folder with
// project.db, artifacts/, workspace/, skills/, backups/, exports/. Project properties live in project.db's meta
// table. Thread-safe; every method except list()/find() does file I/O, so call them off the GUI thread.
class ProjectStore {
 public:
  ProjectStore(std::filesystem::path indexFile, std::filesystem::path root);

  [[nodiscard]] const std::filesystem::path& root() const noexcept { return root_; }
  // Index entries whose folder or database is gone, as "id: reason" (shown once at start).
  [[nodiscard]] const std::vector<std::string>& problems() const noexcept { return problems_; }

  core::projects::ProjectInfo create(const NewProject& request);
  [[nodiscard]] std::vector<core::projects::ProjectInfo> list() const;
  [[nodiscard]] std::optional<core::projects::ProjectInfo> find(const std::string& id) const;
  // Writes the properties to project.db (meta) and the index. Fields id and dir are keys, not changed.
  core::projects::ProjectInfo update(core::projects::ProjectInfo project, std::int64_t nowUs);
  // Spec 9.1: deleting moves the folder to the OS trash (or <root>/.trash when there is none). Returns where it went.
  std::filesystem::path moveToTrash(const std::string& id);

  // Writes <file> (.odproj, ZIP): manifest.json with SHA-256 of every file, a consistent copy of project.db (MCP
  // secrets stripped), artifacts/ and skills/. Never workspace/ or backups/.
  void exportProject(const std::string& id, const std::filesystem::path& file, const ExportExtras& extras);
  // Validates the manifest, every hash and every path (zip-slip), upgrades the schema, turns off and distrusts the
  // project's skills and MCP servers and drops permission grants. The project keeps its id (the audit chain covers
  // it), so importing a project that is already here fails.
  core::projects::ProjectInfo importProject(const std::filesystem::path& file, std::int64_t nowUs,
                                            const ImportLimits& limits = {});

 private:
  void load();
  void saveIndex() const;
  [[nodiscard]] std::filesystem::path uniqueDir(const std::string& name) const;

  std::filesystem::path indexFile_;
  std::filesystem::path root_;
  mutable std::mutex mutex_;
  std::map<std::string, core::projects::ProjectInfo> projects_;
  std::vector<std::string> problems_;
};

// Reads a project's meta table.
[[nodiscard]] core::projects::ProjectInfo readProjectMeta(const std::filesystem::path& dbPath);

}  // namespace od::infra::projects
