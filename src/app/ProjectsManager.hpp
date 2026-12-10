#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>

#include "od/core/events/EventBus.hpp"
#include "od/core/permissions/Permission.hpp"
#include "od/core/projects/Project.hpp"
#include "od/core/tools/ITool.hpp"
#include "od/core/util/Clock.hpp"
#include "od/core/util/Uuid.hpp"
#include "od/infra/db/DbReadPool.hpp"
#include "od/infra/db/DbWriteQueue.hpp"
#include "od/infra/projects/ProjectStore.hpp"

namespace od::app {

// One open project: its own writer thread and read pool on project.db (spec 9.2). The reader dies first: its queries
// may flush the writer.
struct ProjectSession {
  core::projects::ProjectInfo info;
  std::shared_ptr<infra::db::DbWriteQueue> writer;
  std::unique_ptr<infra::db::DbReadPool> reader;

  ProjectSession() = default;
  ProjectSession(const ProjectSession&) = delete;
  ProjectSession& operator=(const ProjectSession&) = delete;
  ProjectSession(ProjectSession&&) = delete;
  ProjectSession& operator=(ProjectSession&&) = delete;
  ~ProjectSession() {
    reader.reset();
    writer.reset();
  }
};

// Projects (spec 9.1): the store on disk plus the open sessions. Events and audit records of an open project go to
// its project.db (writerFor). Thread-safe; open(), close() and the store's methods do file I/O, so call them off the
// GUI thread.
class ProjectsManager {
 public:
  ProjectsManager(std::filesystem::path indexFile, std::filesystem::path root,
                  infra::db::DbWriteQueue::ErrorHandler onWriterError);
  ~ProjectsManager();
  ProjectsManager(const ProjectsManager&) = delete;
  ProjectsManager& operator=(const ProjectsManager&) = delete;
  ProjectsManager(ProjectsManager&&) = delete;
  ProjectsManager& operator=(ProjectsManager&&) = delete;

  [[nodiscard]] infra::projects::ProjectStore& store() noexcept { return store_; }

  // Opens project.db (idempotent) and returns the session; throws if there is no such project.
  std::shared_ptr<ProjectSession> open(const std::string& id);
  [[nodiscard]] std::shared_ptr<ProjectSession> session(const std::string& id) const;
  // Drains its writes and waits for its reads (before archiving, deleting or exporting it).
  void close(const std::string& id);
  // Saves the properties and refreshes an open session's copy.
  core::projects::ProjectInfo update(core::projects::ProjectInfo project, std::int64_t nowUs);
  // The writer of an open project, or nullptr (then the caller writes to app.db).
  [[nodiscard]] std::shared_ptr<infra::db::DbWriteQueue> writerFor(const std::string& projectId) const;

 private:
  infra::projects::ProjectStore store_;
  infra::db::DbWriteQueue::ErrorHandler onWriterError_;
  mutable std::mutex mutex_;
  std::map<std::string, std::shared_ptr<ProjectSession>> sessions_;
};

// Permission policy of a project (spec 9.1, 11.2): the global rules plus the project's own (which win), its workspace
// and extra folders as roots, and its taint setting.
[[nodiscard]] core::permissions::Policy projectPolicy(const core::projects::ProjectInfo& project,
                                                      const core::permissions::Policy& global);
// Tool context of a project: its folders, its backups folder, its id.
[[nodiscard]] core::tools::ToolContext projectToolContext(const core::projects::ProjectInfo& project);
// The tools a project offers: built-ins, and only its own MCP servers.
[[nodiscard]] std::function<bool(const core::tools::ITool&)> projectToolFilter(
    const core::projects::ProjectInfo& project);

// artifact.save (spec 9.2): the model saves a result as a new version of a project artifact, with provenance.
void registerArtifactTool(core::tools::ToolRegistry& registry, ProjectsManager& projects, core::events::EventBus& bus,
                          const core::util::IClock& clock, core::util::UuidV7Generator& ids);

}  // namespace od::app
