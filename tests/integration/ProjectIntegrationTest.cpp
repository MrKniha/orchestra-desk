// Projects (spec 9.1, 9.2, acceptance 29-30): storage, artifacts with versions, .odproj export/import, routing.
#include <filesystem>
#include <fstream>
#include <sstream>

#include <gtest/gtest.h>

#include "od/core/projects/Project.hpp"
#include "od/infra/archive/Zip.hpp"
#include "od/infra/db/ActivityRepository.hpp"
#include "od/infra/db/AppSchema.hpp"
#include "od/infra/db/ArtifactRepository.hpp"
#include "od/infra/db/AuditRepository.hpp"
#include "od/infra/db/ConversationRepository.hpp"
#include "od/infra/projects/ProjectStore.hpp"

#include "AppContext.hpp"

namespace fs = std::filesystem;
using namespace od::infra;
using nlohmann::json;
using od::core::projects::ProjectInfo;

namespace {

std::string slurp(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  std::stringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

void write(const fs::path& p, const std::string& text) {
  fs::create_directories(p.parent_path());
  std::ofstream(p, std::ios::binary) << text;
}

class ProjectTest : public ::testing::Test {
 protected:
  fs::path base = fs::temp_directory_path() / "od_project_it";
  std::unique_ptr<projects::ProjectStore> store;

  void SetUp() override {
    fs::remove_all(base);
    store = std::make_unique<projects::ProjectStore>(base / "data" / "projects.json", base / "Projects");
  }
  void TearDown() override {
    store.reset();
    std::error_code ec;
    fs::remove_all(base, ec);
  }

  ProjectInfo make(const std::string& id, const std::string& name, const std::string& tmpl = "standard") {
    projects::NewProject r;
    r.id = id;
    r.name = name;
    r.permissionTemplate = tmpl;
    r.nowUs = 1000;
    return store->create(r);
  }
};

}  // namespace

TEST_F(ProjectTest, CreatesFolderLayoutAndPersistsMeta) {
  const auto p = make("p1", "Účty 2026", "read-only");
  EXPECT_EQ(p.dir, base / "Projects" / "ucty-2026");
  for (const auto& sub : {"artifacts", "workspace", "skills", "backups", "exports"}) {
    EXPECT_TRUE(fs::is_directory(p.dir / sub)) << sub;
  }
  {
    auto d = db::Database::open(p.dbPath());
    EXPECT_EQ(db::schemaVersion(d), static_cast<int>(db::projectMigrations().size()));
  }
  EXPECT_EQ(p.rules.size(), 4U);  // read-only template: no write, delete, execute, external side effects

  // A second project with the same name gets its own folder; a non-empty folder is refused.
  EXPECT_EQ(make("p2", "Účty 2026").dir, base / "Projects" / "ucty-2026-2");
  write(base / "busy" / "x.txt", "x");
  projects::NewProject r;
  r.id = "p3";
  r.name = "Busy";
  r.dir = base / "busy";
  EXPECT_THROW(store->create(r), std::runtime_error);

  auto changed = p;
  changed.name = "Renamed";
  changed.archived = true;
  changed.instructions = "Be brief.";
  changed.skills = {"pdf"};
  changed.limits.maxAgents = 3;
  store->update(changed, 2000);

  store = std::make_unique<projects::ProjectStore>(base / "data" / "projects.json", base / "Projects");
  const auto again = store->find("p1");
  ASSERT_TRUE(again);
  EXPECT_EQ(again->name, "Renamed");
  EXPECT_TRUE(again->archived);
  EXPECT_EQ(again->instructions, "Be brief.");
  EXPECT_EQ(again->skills, std::vector<std::string>{"pdf"});
  EXPECT_EQ(again->limits.maxAgents, 3);
  EXPECT_EQ(again->limits.maxParallelTasks, 4);
  EXPECT_EQ(again->updatedUs, 2000);
  EXPECT_EQ(store->list().size(), 2U);
}

TEST_F(ProjectTest, DeleteMovesTheFolderAway) {
  const auto p = make("p1", "Trash me");
  const auto where = store->moveToTrash("p1");
  EXPECT_FALSE(fs::exists(p.dir));
  EXPECT_TRUE(fs::exists(where / "project.db"));
  EXPECT_FALSE(store->find("p1"));
  store = std::make_unique<projects::ProjectStore>(base / "data" / "projects.json", base / "Projects");
  EXPECT_TRUE(store->list().empty());
  std::error_code ec;
  fs::remove_all(where, ec);
}

TEST_F(ProjectTest, ArtifactsAreVersionedWithProvenanceAndTamperChecks) {
  const auto p = make("p1", "Artifacts");
  auto d = db::Database::open(p.dbPath());
  db::NewArtifactVersion n;
  n.id = "a1";
  n.name = "report";
  n.fileName = "report.md";
  n.content = "# Report\nfirst\n";
  n.author = "agent:writer";
  n.taskId = "t1";
  n.nowUs = 10;
  n.provenance = {{"agent", "writer", "{}"}, {"task", "t1", "{}"}, {"input", "data/a.csv", "{}"}};
  const auto v1 = db::ArtifactRepository::save(d, p.artifactsDir(), n);
  EXPECT_EQ(v1.version, 1);
  EXPECT_FALSE(v1.parentVersion);
  EXPECT_TRUE(fs::exists(p.artifactsDir() / "a1" / "v1" / "report.md"));

  n.id = "ignored-for-existing-names";
  n.content = "# Report\nsecond\n";
  n.provenance = {{"agent", "writer", "{}"}};
  n.nowUs = 20;
  const auto v2 = db::ArtifactRepository::save(d, p.artifactsDir(), n);
  EXPECT_EQ(v2.artifactId, "a1");
  EXPECT_EQ(v2.version, 2);
  EXPECT_EQ(v2.parentVersion, 1);

  const auto versions = db::ArtifactRepository::versions(d, "a1");
  ASSERT_EQ(versions.size(), 2U);
  EXPECT_EQ(versions[1].provenance.size(), 3U);
  EXPECT_EQ(versions[1].provenance[2].ref, "data/a.csv");
  EXPECT_EQ(db::ArtifactRepository::read(d, p.artifactsDir(), "a1", 1), "# Report\nfirst\n");

  // Restore makes a new version with the old content (spec 9.2).
  const auto v3 = db::ArtifactRepository::restore(d, p.artifactsDir(), "a1", 1, "user", 30);
  EXPECT_EQ(v3.version, 3);
  EXPECT_EQ(v3.parentVersion, 2);
  EXPECT_EQ(db::ArtifactRepository::read(d, p.artifactsDir(), "a1", 3), "# Report\nfirst\n");
  EXPECT_EQ(db::ArtifactRepository::find(d, "report")->currentVersion, 3);
  EXPECT_EQ(db::ArtifactRepository::search(d, "second"), std::vector<std::string>{});  // index holds the latest
  EXPECT_EQ(db::ArtifactRepository::search(d, "first"), std::vector<std::string>{"a1"});

  // Versions are immutable, and a changed file is detected.
  EXPECT_THROW(d.exec("UPDATE artifact_versions SET sha256 = 'x' WHERE version = 1"), db::DbError);
  write(p.artifactsDir() / "a1" / "v2" / "report.md", "edited outside");
  EXPECT_THROW((void)db::ArtifactRepository::read(d, p.artifactsDir(), "a1", 2), std::runtime_error);

  n.name = "bad";
  n.fileName = "../escape.md";
  EXPECT_THROW(db::ArtifactRepository::save(d, p.artifactsDir(), n), std::runtime_error);
}

TEST_F(ProjectTest, ExportImportRoundTripKeepsHistoryAndDropsSecrets) {
  auto p = make("p1", "Round trip");
  p.skills = {"helper"};
  p.mcpServers = {"files"};
  p.folders = {(base / "elsewhere").string()};
  store->update(p, 1500);
  {
    auto d = db::Database::open(p.dbPath());
    od::core::chat::ConversationSummary c{"c1", "p1", "Plan", 1, 1, false};
    db::ConversationRepository::create(d, c);
    db::ConversationRepository::appendMessage(
        d, {"m1", "c1", std::nullopt, od::core::chat::Role::User, "Analyze data/", 2, std::nullopt});
    od::core::events::ActivityEvent ev;
    ev.id = "e1";
    ev.projectId = "p1";
    ev.type = od::core::events::EventType::Plan;
    ev.status = od::core::events::EventStatus::Ok;
    ev.summary = "plan";
    db::ActivityRepository::insert(d, ev);
    for (int i = 0; i < 3; ++i) {
      od::core::audit::AuditEntry a;
      a.projectId = "p1";
      a.timeUs = 10 + i;
      a.actor = "user";
      a.action = "tool_call";
      a.target = "fs.read";
      a.paramsJson = "{}";
      a.result = "ok";
      db::AuditRepository::append(d, a);
    }
    db::NewArtifactVersion n{"a1", "report", "report.md", "v1 text", "assistant", std::nullopt, "", 5, {}};
    db::ArtifactRepository::save(d, p.artifactsDir(), n);
    n.content = "v2 text";
    db::ArtifactRepository::save(d, p.artifactsDir(), n);
    d.exec(
        "INSERT INTO permission_grants(id, kind, scope_id, tool, risk, created_us)"
        " VALUES('g1', 'task', 't', 'builtin:fs.write', 'write', 1)");
    d.exec(R"(INSERT INTO project_mcp_servers(name, source, config_json, enabled, trusted)
              VALUES('own', 'project', '{"url":"https://user:hunter2@x.test/mcp","headers":{"Authorization":"Bearer sk-own-SECRET"}}', 1, 1))");
  }
  write(p.skillsDir() / "local" / "SKILL.md", "---\nname: local\n---\n");
  const fs::path skillDir = base / "lib" / "helper";
  write(skillDir / "SKILL.md", "---\nname: helper\n---\n");

  projects::ExportExtras extras;
  extras.mcpServers["files"] =
      json{{"command", "srv"}, {"env", {{"TOKEN", "sk-live-TOPSECRET"}, {"REF", "${secret:files}"}}}};
  extras.skills["helper"] = skillDir;
  extras.appVersion = "0.7.0";
  extras.nowUs = 99;
  const fs::path file = base / "out" / "round.odproj";
  store->exportProject("p1", file, extras);
  ASSERT_TRUE(fs::exists(file));

  // Another computer: another index and root.
  projects::ProjectStore other(base / "other" / "projects.json", base / "other" / "Projects");
  const auto imported = other.importProject(file, 5000);
  EXPECT_EQ(imported.id, "p1");
  EXPECT_EQ(imported.name, "Round trip");
  EXPECT_TRUE(imported.skills.empty());
  EXPECT_TRUE(imported.mcpServers.empty());
  EXPECT_TRUE(imported.folders.empty());
  EXPECT_TRUE(fs::exists(imported.dir / "skills" / "local" / "SKILL.md"));
  EXPECT_TRUE(fs::exists(imported.dir / "skills" / "helper" / "SKILL.md"));
  EXPECT_FALSE(fs::exists(imported.dir / "manifest.json"));

  auto d = db::Database::open(imported.dbPath());
  EXPECT_EQ(db::ConversationRepository::activeBranch(d, "c1").size(), 1U);
  EXPECT_EQ(db::ActivityRepository::count(d, "p1"), 1);
  EXPECT_TRUE(db::AuditRepository::verify(d, "p1").ok);
  EXPECT_EQ(db::AuditRepository::list(d, "p1").size(), 3U);
  EXPECT_EQ(db::ArtifactRepository::versions(d, "a1").size(), 2U);
  EXPECT_EQ(db::ArtifactRepository::read(d, imported.artifactsDir(), "a1", 1), "v1 text");
  auto grants = d.prepare("SELECT COUNT(*) FROM permission_grants");
  ASSERT_TRUE(grants.step());
  EXPECT_EQ(grants.int64(0), 0);
  auto servers = d.prepare("SELECT name, enabled, trusted, config_json FROM project_mcp_servers ORDER BY name");
  std::map<std::string, json> configs;
  while (servers.step()) {
    EXPECT_EQ(servers.int64(1), 0) << servers.text(0);
    EXPECT_EQ(servers.int64(2), 0) << servers.text(0);
    configs[servers.text(0)] = json::parse(servers.text(3));
  }
  ASSERT_EQ(configs.size(), 2U);
  EXPECT_EQ(configs["files"]["env"]["REF"], "${secret:files}");
  EXPECT_EQ(configs["files"]["env"]["TOKEN"], "");
  EXPECT_EQ(configs["own"]["url"], "https://x.test/mcp");
  auto skills = d.prepare("SELECT enabled, trusted FROM project_skills WHERE name = 'helper'");
  ASSERT_TRUE(skills.step());
  EXPECT_EQ(skills.int64(0), 0);

  // No secret anywhere in what was exported (spec 9.2, acceptance 29).
  const fs::path unpacked = base / "unpacked";
  fs::create_directories(unpacked);
  archive::unpackZip(file, unpacked, {});
  for (const auto& e : fs::recursive_directory_iterator(unpacked)) {
    if (e.is_regular_file()) {
      const auto bytes = slurp(e.path());
      for (const char* secret : {"TOPSECRET", "sk-own-SECRET", "hunter2"}) {
        EXPECT_EQ(bytes.find(secret), std::string::npos) << secret << " in " << e.path();
      }
    }
  }

  // The same project cannot be imported twice.
  EXPECT_THROW(other.importProject(file, 6000), std::runtime_error);
}

TEST_F(ProjectTest, ImportRejectsTamperedAndUnsafeArchives) {
  make("p1", "Source");
  const fs::path good = base / "good.odproj";
  store->exportProject("p1", good, {});
  projects::ProjectStore other(base / "other" / "projects.json", base / "other" / "Projects");

  const fs::path dir = base / "parts";
  fs::create_directories(dir);
  archive::unpackZip(good, dir, {});
  const auto manifest = slurp(dir / "manifest.json");
  const auto dbBytes = slurp(dir / "project.db");
  const auto pack = [&](const fs::path& out, const std::vector<std::pair<std::string, std::string>>& entries) {
    archive::ZipWriter z(out);
    for (const auto& [name, bytes] : entries) {
      z.addBytes(name, bytes);
    }
    z.close();
  };

  const fs::path tampered = base / "tampered.odproj";
  pack(tampered, {{"manifest.json", manifest}, {"project.db", dbBytes + "x"}});
  EXPECT_THROW(other.importProject(tampered, 1), std::runtime_error);

  const fs::path slip = base / "slip.odproj";
  pack(slip, {{"manifest.json", manifest}, {"project.db", dbBytes}, {"../evil.txt", "boom"}});
  EXPECT_THROW(other.importProject(slip, 1), std::runtime_error);
  EXPECT_FALSE(fs::exists(base / "other" / "evil.txt"));

  const fs::path extra = base / "extra.odproj";
  pack(extra, {{"manifest.json", manifest}, {"project.db", dbBytes}, {"artifacts/x.txt", "unlisted"}});
  EXPECT_THROW(other.importProject(extra, 1), std::runtime_error);

  auto newer = json::parse(manifest);
  newer["formatVersion"] = 99;
  const fs::path future = base / "future.odproj";
  pack(future, {{"manifest.json", newer.dump()}, {"project.db", dbBytes}});
  EXPECT_THROW(other.importProject(future, 1), std::runtime_error);

  EXPECT_TRUE(other.list().empty());
  for (const auto& e : fs::directory_iterator(base / "other" / "Projects")) {
    ADD_FAILURE() << "left behind: " << e.path();
  }
  EXPECT_NO_THROW(other.importProject(good, 1));
}

TEST(ProjectCore, SlugsManifestsAndSecrets) {
  using namespace od::core::projects;
  EXPECT_EQ(slugify("Žltý kôň / 2026!"), "zlty-kon-2026");
  EXPECT_EQ(slugify("   "), "project");
  EXPECT_EQ(slugify("CON"), "project-con");
  EXPECT_LE(slugify(std::string(300, 'a')).size(), 48U);
  EXPECT_TRUE(isSafeRelativePath("artifacts/a/v1/x.md"));
  for (const char* bad : {"../x", "/etc/passwd", "a/../../b", "C:/x", "a\\b", "", "a//b"}) {
    EXPECT_FALSE(isSafeRelativePath(bad)) << bad;
  }
  const std::string hash(64, 'a');
  EXPECT_THROW((void)parseManifest("{}", 4), std::runtime_error);
  EXPECT_THROW((void)parseManifest(json{{"format", "odproj"},
                                        {"formatVersion", 1},
                                        {"schemaVersion", 9},
                                        {"projectId", "p"},
                                        {"name", "n"},
                                        {"files", {{"project.db", hash}}}}
                                       .dump(),
                                   4),
               std::runtime_error);
  EXPECT_THROW((void)parseManifest(json{{"format", "odproj"},
                                        {"formatVersion", 1},
                                        {"schemaVersion", 4},
                                        {"projectId", "p"},
                                        {"name", "n"},
                                        {"files", {{"project.db", hash}, {"../x", hash}}}}
                                       .dump(),
                                   4),
               std::runtime_error);
  const auto ok = parseManifest(json{{"format", "odproj"},
                                     {"formatVersion", 1},
                                     {"schemaVersion", 4},
                                     {"projectId", "p-1"},
                                     {"name", "n"},
                                     {"files", {{"project.db", hash}}}}
                                    .dump(),
                                4);
  EXPECT_EQ(ok.projectId, "p-1");
  const auto stripped = stripSecrets(
      json{{"headers", {{"Authorization", "Bearer x"}, {"X", "${secret:k}"}}}, {"url", "https://a:b@h/p"}});
  EXPECT_EQ(stripped["headers"]["Authorization"], "");
  EXPECT_EQ(stripped["headers"]["X"], "${secret:k}");
  EXPECT_EQ(stripped["url"], "https://h/p");
}

TEST(ProjectApp, OpenProjectGetsItsEventsAuditAndPolicy) {
  const auto base = fs::temp_directory_path() / "od_project_app";
  fs::remove_all(base);
  {
    od::app::AppOptions opt;
    opt.dataDir = base;
    opt.consoleLog = false;
    opt.useOsKeychain = false;
    opt.env = {};
    od::app::AppContext ctx(opt);
    EXPECT_EQ(ctx.projectsRoot(), base / "Projects");
    projects::NewProject r;
    r.id = "p1";
    r.name = "Routed";
    r.nowUs = 1;
    const auto p = ctx.projects().store().create(r);
    auto session = ctx.projects().open("p1");
    EXPECT_EQ(ctx.projects().open("p1"), session);

    od::core::events::ActivityEvent ev;
    ev.projectId = "p1";
    ev.type = od::core::events::EventType::Plan;
    ev.status = od::core::events::EventStatus::Ok;
    ev.summary = "project event";
    ctx.eventBus().publish(ev);
    ev.projectId = "global";
    ev.summary = "global event";
    ctx.eventBus().publish(ev);
    session->writer->flush();
    ctx.dbWriter().flush();
    {
      auto d = db::Database::open(p.dbPath());
      EXPECT_EQ(db::ActivityRepository::count(d, "p1"), 1);
      EXPECT_EQ(db::ActivityRepository::count(d, "global"), 0);
      auto app = db::Database::open(ctx.appDbPath());
      EXPECT_EQ(db::ActivityRepository::count(app, "p1"), 0);
    }

    // The project's policy: its workspace, the global rules plus its own (which win).
    od::core::permissions::Policy global;
    global.workspaceRoots = {"/global/ws"};
    global.rules = od::core::permissions::globalRulesFromJson(
        json::array({{{"id", "g"}, {"risk", "write"}, {"decision", "allow"}}}));
    auto info = p;
    info.rules = od::core::projects::templateRules("read-only");
    const auto policy = od::app::projectPolicy(info, global);
    od::core::permissions::Request q;
    q.tool = "builtin:fs.write";
    q.risk = od::core::tools::RiskClass::Write;
    q.projectId = "p1";
    q.path = policy.workspaceRoots.front() + "/out.txt";
    EXPECT_EQ(od::core::permissions::decide(policy, {}, q).decision, od::core::permissions::Decision::Deny);
    q.path = "/global/ws/out.txt";
    EXPECT_EQ(od::core::permissions::decide(policy, {}, q).decision, od::core::permissions::Decision::Deny);
    q.risk = od::core::tools::RiskClass::Read;
    q.tool = "builtin:fs.read";
    q.path = policy.workspaceRoots.front() + "/in.txt";
    EXPECT_EQ(od::core::permissions::decide(policy, {}, q).decision, od::core::permissions::Decision::Allow);

    ctx.projects().close("p1");
    EXPECT_FALSE(ctx.projects().session("p1"));
  }
  fs::remove_all(base);
}
