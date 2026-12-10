#include "ProjectsManager.hpp"

#include <future>
#include <set>

#include "od/core/tools/Diff.hpp"
#include "od/infra/db/AppSchema.hpp"
#include "od/infra/db/ArtifactRepository.hpp"

#include "AgentManager.hpp"

namespace od::app {
namespace {

namespace fs = std::filesystem;
using core::projects::ProjectInfo;
using nlohmann::json;

std::string rootOf(const fs::path& p) {
  std::error_code ec;
  return fs::weakly_canonical(p, ec).generic_string();
}

}  // namespace

ProjectsManager::ProjectsManager(fs::path indexFile, fs::path root, infra::db::DbWriteQueue::ErrorHandler onWriterError)
    : store_(std::move(indexFile), std::move(root)), onWriterError_(std::move(onWriterError)) {}

ProjectsManager::~ProjectsManager() {
  std::map<std::string, std::shared_ptr<ProjectSession>> sessions;
  {
    std::lock_guard guard(mutex_);
    sessions.swap(sessions_);
  }
  sessions.clear();
}

std::shared_ptr<ProjectSession> ProjectsManager::open(const std::string& id) {
  std::lock_guard guard(mutex_);
  if (const auto it = sessions_.find(id); it != sessions_.end()) {
    return it->second;
  }
  const auto info = store_.find(id);
  if (!info) {
    throw std::runtime_error("no such project: " + id);
  }
  {
    auto d = infra::db::Database::open(info->dbPath());
    infra::db::migrate(d, infra::db::projectMigrations());
  }
  auto s = std::make_shared<ProjectSession>();
  s->info = *info;
  s->writer =
      std::make_shared<infra::db::DbWriteQueue>([path = info->dbPath()] { return infra::db::Database::open(path); },
                                                infra::db::DbWriteQueue::Options{}, onWriterError_);
  s->reader = std::make_unique<infra::db::DbReadPool>(info->dbPath());
  sessions_[id] = s;
  return s;
}

std::shared_ptr<ProjectSession> ProjectsManager::session(const std::string& id) const {
  std::lock_guard guard(mutex_);
  const auto it = sessions_.find(id);
  return it == sessions_.end() ? nullptr : it->second;
}

void ProjectsManager::close(const std::string& id) {
  std::shared_ptr<ProjectSession> s;
  {
    std::lock_guard guard(mutex_);
    const auto it = sessions_.find(id);
    if (it == sessions_.end()) {
      return;
    }
    s = std::move(it->second);
    sessions_.erase(it);
  }
  if (s->reader) {
    s->reader->waitForDone();
  }
  if (s->writer) {
    s->writer->flush();
  }
}

ProjectInfo ProjectsManager::update(ProjectInfo project, std::int64_t nowUs) {
  auto saved = store_.update(std::move(project), nowUs);
  std::lock_guard guard(mutex_);
  if (const auto it = sessions_.find(saved.id); it != sessions_.end()) {
    it->second->info = saved;
  }
  return saved;
}

std::shared_ptr<infra::db::DbWriteQueue> ProjectsManager::writerFor(const std::string& projectId) const {
  std::lock_guard guard(mutex_);
  const auto it = sessions_.find(projectId);
  return it == sessions_.end() ? nullptr : it->second->writer;
}

core::permissions::Policy projectPolicy(const ProjectInfo& project, const core::permissions::Policy& global) {
  core::permissions::Policy p;
  p.workspaceRoots.push_back(rootOf(project.workspace()));
  for (const auto& folder : project.folders) {
    if (fs::path(folder).is_absolute()) {
      p.workspaceRoots.push_back(rootOf(folder));
    }
  }
  p.readRoots = global.readRoots;
  p.rules = {orchestrationRule()};
  p.rules.insert(p.rules.end(), global.rules.begin(), global.rules.end());
  const auto own = core::projects::projectRules(project);
  p.rules.insert(p.rules.end(), own.begin(), own.end());
  p.trustTaintedContext = project.trustTaintedContext;
  return p;
}

core::tools::ToolContext projectToolContext(const ProjectInfo& project) {
  core::tools::ToolContext c;
  c.roots.emplace_back(rootOf(project.workspace()));
  for (const auto& folder : project.folders) {
    if (fs::path(folder).is_absolute()) {
      c.roots.emplace_back(rootOf(folder));
    }
  }
  c.backupDir = project.backupsDir();
  c.projectId = project.id;
  return c;
}

std::function<bool(const core::tools::ITool&)> projectToolFilter(const ProjectInfo& project) {
  return [servers = std::set<std::string>(project.mcpServers.begin(), project.mcpServers.end())](
             const core::tools::ITool& tool) {
    const auto source = tool.source();
    if (source.starts_with("mcp:")) {
      return servers.contains(source.substr(4));
    }
    return true;
  };
}

namespace {

class ArtifactSave final : public core::tools::ITool {
 public:
  ArtifactSave(ProjectsManager& projects, core::events::EventBus& bus, const core::util::IClock& clock,
               core::util::UuidV7Generator& ids)
      : projects_(projects), bus_(bus), clock_(clock), ids_(ids) {}

  [[nodiscard]] std::string name() const override { return "artifact.save"; }
  [[nodiscard]] std::string description() const override {
    return "Save a result (report, document, data) as a project artifact. Saving under an existing name creates a "
           "new version; older versions stay available. Only inside projects.";
  }
  [[nodiscard]] json inputSchema() const override {
    return {{"type", "object"},
            {"properties",
             {{"name", {{"type", "string"}, {"description", "artifact name, unique in the project"}}},
              {"content", {{"type", "string"}}},
              {"file_name", {{"type", "string"}, {"description", "e.g. report.md; defaults to the name"}}},
              {"note", {{"type", "string"}, {"description", "what changed"}}},
              {"inputs",
               {{"type", "array"},
                {"items", {{"type", "string"}}},
                {"description", "artifacts or files this was made from"}}}}},
            {"required", json::array({"name", "content"})},
            {"additionalProperties", false}};
  }

  [[nodiscard]] core::tools::PreparedCall prepare(const core::tools::ToolContext& context,
                                                  const json& args) const override {
    core::tools::PreparedCall p;
    p.risk = core::tools::RiskClass::Write;
    const auto session = projects_.session(context.projectId);
    if (!session) {
      p.error = "artifacts exist only in projects; open a project first";
      return p;
    }
    if (!args.contains("name") || !args["name"].is_string() || !args.contains("content") ||
        !args["content"].is_string()) {
      p.error = "name and content are required strings";
      return p;
    }
    const auto name = args["name"].get<std::string>();
    const auto& content = args["content"].get_ref<const std::string&>();
    p.summary = "Save artifact " + name + " (" + std::to_string(content.size()) + " bytes)";
    p.preview = {{"artifact", name}, {"bytes", content.size()}};
    // Read-only look at the current version, so the dialog shows what changes.
    try {
      auto d = infra::db::Database::open(session->info.dbPath(), {.readOnly = true});
      if (const auto info = infra::db::ArtifactRepository::find(d, name); info && info->currentVersion > 0) {
        const auto before =
            infra::db::ArtifactRepository::read(d, session->info.artifactsDir(), info->id, info->currentVersion);
        const auto diff = core::tools::unifiedDiff(before, content, name + " v" + std::to_string(info->currentVersion),
                                                   name + " (new)");
        p.preview["diff"] = diff.unified;
        p.preview["version"] = info->currentVersion + 1;
      } else {
        p.preview["version"] = 1;
      }
    } catch (const std::exception& e) {
      p.preview["note"] = std::string("current version unreadable: ") + e.what();
    }
    return p;
  }

  core::tools::ToolResult execute(const core::tools::ToolContext& context, const json& args,
                                  const core::tools::PreparedCall&) override {
    const auto session = projects_.session(context.projectId);
    if (!session) {
      return {false, "the project is closed", json::object(), false};
    }
    infra::db::NewArtifactVersion n;
    n.id = ids_.next();
    n.name = args.value("name", "");
    n.fileName = args.value("file_name", "");
    n.content = args.value("content", "");
    n.note = args.value("note", "");
    n.author = context.agentId.empty() || context.agentId == "chat" ? "assistant" : "agent:" + context.agentId;
    n.nowUs = clock_.wallTimeUs();
    if (!context.agentId.empty()) {
      n.provenance.push_back({"agent", context.agentId, "{}"});
    }
    if (!context.taskId.empty()) {
      // The chat passes its conversation id as the task; agents pass real task ids (M8).
      const bool chat = context.agentId == "chat";
      n.provenance.push_back({chat ? "conversation" : "task", context.taskId, "{}"});
      if (!chat) {
        n.taskId = context.taskId;
      }
    }
    if (const auto it = args.find("inputs"); it != args.end() && it->is_array()) {
      for (const auto& input : *it) {
        if (input.is_string()) {
          n.provenance.push_back({"input", input.get<std::string>(), "{}"});
        }
      }
    }
    auto promise = std::make_shared<std::promise<infra::db::ArtifactVersion>>();
    auto result = promise->get_future();
    session->writer->post([promise, n = std::move(n), dir = session->info.artifactsDir()](infra::db::Database& db) {
      try {
        promise->set_value(infra::db::ArtifactRepository::save(db, dir, n));
      } catch (...) {
        promise->set_exception(std::current_exception());
        throw;  // rolls the job back
      }
    });
    try {
      const auto v = result.get();
      core::events::ActivityEvent ev;
      ev.projectId = context.projectId;
      if (!context.agentId.empty()) ev.agentId = context.agentId;
      ev.type = core::events::EventType::ArtifactCreated;
      ev.status = core::events::EventStatus::Ok;
      ev.summary = "Artifact " + args.value("name", "") + " v" + std::to_string(v.version);
      ev.outputJson = json{{"artifact_id", v.artifactId}, {"version", v.version}, {"sha256", v.sha256}}.dump();
      bus_.publish(std::move(ev));
      return {true,
              "Saved artifact " + args.value("name", "") + " as version " + std::to_string(v.version) + ".",
              {{"artifact_id", v.artifactId}, {"version", v.version}, {"sha256", v.sha256}},
              false};
    } catch (const std::exception& e) {
      return {false, std::string("saving the artifact failed: ") + e.what(), json::object(), false};
    }
  }

 private:
  ProjectsManager& projects_;
  core::events::EventBus& bus_;
  const core::util::IClock& clock_;
  core::util::UuidV7Generator& ids_;
};

}  // namespace

void registerArtifactTool(core::tools::ToolRegistry& registry, ProjectsManager& projects, core::events::EventBus& bus,
                          const core::util::IClock& clock, core::util::UuidV7Generator& ids) {
  registry.add(std::make_unique<ArtifactSave>(projects, bus, clock, ids));
}

}  // namespace od::app
