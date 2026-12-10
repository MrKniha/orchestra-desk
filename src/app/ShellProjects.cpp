// Projects in the shell (spec 5.2.4, 5.8, 9.1, 9.2): sidebar section, wizard, project view, artifacts, settings,
// export and import. Store calls do file I/O, so they run on the pool and report back through an Inbox.
#include <future>
#include <optional>
#include <set>

#include <QDateTime>
#include <QFileDialog>
#include <QPushButton>
#include <QTabBar>
#include <QThreadPool>
#include <QTimer>

#include "od/core/BuildInfo.hpp"
#include "od/core/tools/Diff.hpp"
#include "od/core/util/Inbox.hpp"
#include "od/infra/db/ActivityRepository.hpp"
#include "od/infra/db/ArtifactRepository.hpp"
#include "od/infra/skills/SkillTools.hpp"
#include "od/ui/MainWindow.hpp"
#include "od/ui/Sidebar.hpp"
#include "od/ui/activity/ActivityPanel.hpp"
#include "od/ui/permissions/PermissionDialog.hpp"
#include "od/ui/projects/ProjectPages.hpp"

#include "ActivityModel.hpp"
#include "AgentManager.hpp"
#include "AppContext.hpp"
#include "ChatController.hpp"
#include "Shell.hpp"

namespace od::app {
namespace {

namespace fs = std::filesystem;
using core::projects::ProjectInfo;
using nlohmann::json;

QString q(const std::string& s) {
  return QString::fromStdString(s);
}

fs::path toPath(const QString& s) {
  return fs::path(s.toStdU16String());
}

// Runs work() on the pool; done(result) or fail(message) later on the thread of `context`.
template <typename Work, typename Done>
void offThread(QObject* context, Work work, Done done, std::function<void(const QString&)> fail) {
  using Result = std::invoke_result_t<Work>;
  auto inbox = core::util::Inbox::of(context);
  std::function<void()> task = [work = std::move(work), done = std::move(done), fail = std::move(fail),
                                inbox]() mutable {
    core::util::handoffFence();
    try {
      auto result = std::make_shared<Result>(work());
      inbox.post([done = std::move(done), result]() mutable { done(std::move(*result)); });
    } catch (const std::exception& e) {
      inbox.post([fail, msg = q(e.what())] { fail(msg); });
    }
  };
  core::util::handoffFence();
  QThreadPool::globalInstance()->start(std::move(task));
}

// Everything the overview cards show (spec 5.8), read on a project reader thread.
struct OverviewRead {
  std::vector<infra::db::ArtifactInfo> artifacts;
  std::vector<core::events::ActivityEvent> events;
};

}  // namespace

std::function<bool(const core::tools::ITool&)> Shell::globalToolFilter() {
  // artifact.save and the orchestrator tools need a project.
  return [](const core::tools::ITool& t) { return t.name() != "artifact.save" && t.source() != "orchestrator"; };
}

void Shell::wireProjects() {
  auto* sidebar = window_->sidebar();
  connect(window_.get(), &ui::MainWindow::newProjectRequested, this, &Shell::newProject);
  connect(sidebar, &ui::Sidebar::projectActivated, this, &Shell::openProject);
  connect(sidebar, &ui::Sidebar::projectCloseRequested, this, &Shell::closeProject);
  connect(sidebar, &ui::Sidebar::importProjectRequested, this, &Shell::importProject);
  connect(sidebar, &ui::Sidebar::projectExportRequested, this, &Shell::exportProject);
  connect(sidebar, &ui::Sidebar::projectRenameRequested, this, [this](const QString& id, const QString& name) {
    changeProject(id, [name](ProjectInfo& p) { p.name = name.toStdString(); });
  });
  connect(sidebar, &ui::Sidebar::projectArchiveRequested, this, [this](const QString& id, bool archived) {
    if (archived && active_ && q(active_->info.id) == id) {
      closeProject();
    }
    changeProject(id, [archived](ProjectInfo& p) { p.archived = archived; });
  });
  connect(sidebar, &ui::Sidebar::projectSettingsRequested, this, [this](const QString& id) {
    pendingTab_ = ui::MainWindow::SettingsTab;
    openProject(id);
  });
  connect(sidebar, &ui::Sidebar::projectDeleteRequested, this, &Shell::deleteProject);

  auto* w = window_.get();
  connect(w, &ui::MainWindow::projectTabChanged, this, [this](int tab) {
    if (tab == ui::MainWindow::OverviewTab) {
      refreshOverview();
    } else if (tab == ui::MainWindow::ArtifactsTab) {
      refreshArtifacts();
    } else if (tab == ui::MainWindow::SettingsTab) {
      fillProjectSettings();
    }
  });
  auto* overview = w->overviewPage();
  connect(overview, &ui::ProjectOverviewPage::approveRequested, this, [this] {
    if (auto* d = prompter_->currentDialog()) {
      d->button(core::tools::PromptAnswer::AllowOnce)->click();
    }
  });
  connect(overview, &ui::ProjectOverviewPage::denyRequested, this, [this] {
    if (auto* d = prompter_->currentDialog()) {
      d->button(core::tools::PromptAnswer::Deny)->click();
    }
  });
  connect(prompter_, &ui::PermissionPrompter::pendingChanged, this, [this] { scheduleOverview(); });
  overviewTimer_ = new QTimer(this);
  overviewTimer_->setSingleShot(true);
  overviewTimer_->setInterval(500);
  connect(overviewTimer_, &QTimer::timeout, this, &Shell::refreshOverview);
  connect(&context_.eventBus(), &core::events::EventBus::published, this, [this](const core::events::ActivityEvent& e) {
    if (active_ && e.projectId == active_->info.id) {
      scheduleOverview();
      if (e.type == core::events::EventType::ArtifactCreated) {
        refreshArtifacts();
      }
    }
  });

  auto* artifacts = w->artifactsPage();
  connect(artifacts, &ui::ArtifactsPage::artifactSelected, this, &Shell::loadArtifactVersions);
  connect(artifacts, &ui::ArtifactsPage::versionSelected, this, [this](const QString& id, int version) {
    if (!active_) {
      return;
    }
    auto* page = window_->artifactsPage();
    active_->reader->read(
        [id = id.toStdString(), version, dir = active_->info.artifactsDir()](infra::db::Database& db) {
          try {
            return infra::db::ArtifactRepository::read(db, dir, id, version);
          } catch (const std::exception& e) {
            return std::string("⚠ ") + e.what();
          }
        },
        page, [page, id, version](std::string text) { page->setContent(id, version, q(text)); });
  });
  connect(artifacts, &ui::ArtifactsPage::diffRequested, this, [this](const QString& id, int from, int to) {
    if (!active_) {
      return;
    }
    auto* page = window_->artifactsPage();
    active_->reader->read(
        [id = id.toStdString(), from, to, dir = active_->info.artifactsDir()](infra::db::Database& db) {
          try {
            const auto a = infra::db::ArtifactRepository::read(db, dir, id, from);
            const auto b = infra::db::ArtifactRepository::read(db, dir, id, to);
            return core::tools::unifiedDiff(a, b, "v" + std::to_string(from), "v" + std::to_string(to)).unified;
          } catch (const std::exception& e) {
            return std::string("⚠ ") + e.what();
          }
        },
        page, [page](std::string text) { page->setDiff(q(text)); });
  });
  connect(artifacts, &ui::ArtifactsPage::restoreRequested, this, [this](const QString& id, int version) {
    if (!active_) {
      return;
    }
    // A restore is a new version written by the user (spec 9.2), through the project's writer.
    active_->writer->post([id = id.toStdString(), version, dir = active_->info.artifactsDir(),
                           now = context_.clock().wallTimeUs()](infra::db::Database& db) {
      infra::db::ArtifactRepository::restore(db, dir, id, version, "user", now);
    });
    auto writer = active_->writer;
    offThread(
        this,
        [writer] {
          writer->flush();
          return 0;
        },
        [this, id](int) {
          refreshArtifacts();
          loadArtifactVersions(id);
          window_->showNotice(tr("Restored as a new version."));
        },
        [this](const QString& e) { window_->showNotice(e); });
  });

  auto* settings = w->projectSettingsPage();
  connect(settings, &ui::ProjectSettingsPage::saveRequested, this, &Shell::saveProjectSettings);
  connect(settings, &ui::ProjectSettingsPage::exportRequested, this, &Shell::exportProject);
  refreshProjects();
}

void Shell::refreshProjects() {
  std::vector<ui::ProjectRow> rows;
  for (const auto& p : context_.projects().store().list()) {
    ui::ProjectRow r;
    r.id = q(p.id);
    r.name = q(p.name);
    r.archived = p.archived;
    if (active_ && active_->info.id == p.id) {
      r.status = prompter_->pending() > 0 ? QStringLiteral("waiting")
                 : chat_->isGenerating()  ? QStringLiteral("running")
                                          : QStringLiteral("idle");
    }
    rows.push_back(std::move(r));
  }
  window_->sidebar()->setProjects(rows);
}

void Shell::newProject() {
  auto* dialog =
      new ui::NewProjectDialog(QString::fromStdU16String(context_.projectsRoot().u16string()), window_.get());
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  connect(dialog, &QDialog::accepted, this, [this, dialog] {
    infra::projects::NewProject r;
    r.id = context_.ids().next();
    r.name = dialog->name().toStdString();
    r.description = dialog->description().toStdString();
    r.dir = toPath(dialog->folder());
    r.permissionTemplate = dialog->permissionTemplate().toStdString();
    r.nowUs = context_.clock().wallTimeUs();
    // New projects get the globally enabled skills and MCP servers; the user narrows them in project settings.
    for (const auto& s : context_.skills().list()) {
      if (s.enabled) {
        r.skills.push_back(s.name);
      }
    }
    for (const auto& s : context_.config().effective()["mcp"].value("servers", json::array())) {
      if (s.value("enabled", true)) {
        r.mcpServers.push_back(s.value("name", ""));
      }
    }
    auto& store = context_.projects().store();
    offThread(
        this, [&store, r] { return store.create(r); },
        [this](ProjectInfo p) {
          refreshProjects();
          openProject(q(p.id));
        },
        [this](const QString& e) { window_->showNotice(tr("Project not created: %1").arg(e), 15000); });
  });
  dialog->open();
}

void Shell::openProject(const QString& id) {
  if (active_ && q(active_->info.id) == id) {
    showPendingTab();
    return;
  }
  auto& projects = context_.projects();
  struct Opened {
    std::shared_ptr<ProjectSession> session;
    std::optional<AgentManager::Snapshot> agents;  // set when its AgentManager has to be created
  };
  const bool needAgents = context_.agentManager(id.toStdString()) == nullptr;
  offThread(
      this,
      [&projects, id, needAgents, now = context_.clock().wallTimeUs()] {
        Opened o;
        o.session = projects.open(id.toStdString());
        if (needAgents) {
          // Unfinished work comes back paused (spec 9.5); this writes, so it runs on the project's writer thread.
          auto promise = std::make_shared<std::promise<AgentManager::Snapshot>>();
          auto future = promise->get_future();
          o.session->writer->post([promise, now](infra::db::Database& db) {
            try {
              promise->set_value(AgentManager::loadSnapshot(db, now));
            } catch (...) {
              promise->set_exception(std::current_exception());
            }
          });
          o.agents = future.get();
        }
        return o;
      },
      [this](Opened o) {
        if (o.agents && context_.agentManager(o.session->info.id) == nullptr) {
          attachAgents(context_.startAgents(*o.session, std::move(*o.agents)));
        }
        activateProject(std::move(o.session));
      },
      [this](const QString& e) { window_->showNotice(tr("Project not opened: %1").arg(e), 15000); });
}

void Shell::activateProject(std::shared_ptr<ProjectSession> session) {
  active_ = std::move(session);
  const auto& info = active_->info;
  context_.applyProjectPolicy(info);
  ChatController::Scope scope;
  scope.projectId = info.id;
  scope.writer = active_->writer.get();
  scope.reader = active_->reader.get();
  scope.tools = projectToolContext(info);
  scope.toolFilter = projectToolFilter(info);
  scope.instructions = info.instructions;
  chat_->setScope(std::move(scope));
  applyProjectSkills();
  projectActivity_ = std::make_unique<ActivityModel>(*active_->reader, *active_->writer, context_.eventBus(), info.id);
  window_->activityPanel()->setModel(projectActivity_.get());
  window_->showProject(q(info.name));
  window_->sidebar()->setActiveProject(q(info.id), q(info.name));
  refreshProjects();
  refreshOverview();
  refreshArtifacts();
  fillProjectSettings();
  showPendingTab();
}

void Shell::showPendingTab() {
  if (pendingTab_ != 0) {
    window_->showProjectTab(static_cast<ui::MainWindow::ProjectTab>(pendingTab_));
    pendingTab_ = 0;
  }
}

void Shell::applyProjectSkills() {
  if (context_.options().safeMode) {
    return;
  }
  if (!active_) {
    chat_->setSystemContext([this] { return infra::skills::skillCatalog(context_.skills()); });
    return;
  }
  chat_->setSystemContext([this, skills = active_->info.skills] {
    return infra::skills::skillCatalog(context_.skills(), [&skills](const std::string& name) {
      return std::find(skills.begin(), skills.end(), name) != skills.end();
    });
  });
}

void Shell::closeProject() {
  if (!active_) {
    return;
  }
  ChatController::Scope scope;
  scope.writer = &context_.dbWriter();
  scope.reader = &context_.dbReader();
  scope.tools = context_.toolContext();
  scope.toolFilter = globalToolFilter();
  chat_->setScope(std::move(scope));
  window_->activityPanel()->setModel(activity_.get());
  projectActivity_.reset();
  active_.reset();
  applyProjectSkills();
  window_->showProject({});
  window_->sidebar()->setActiveProject({}, {});
  refreshProjects();
}

void Shell::changeProject(const QString& id, std::function<void(ProjectInfo&)> change) {
  auto current = context_.projects().store().find(id.toStdString());
  if (!current) {
    return;
  }
  change(*current);
  if (current->archived) {
    context_.stopAgents(current->id);  // an archived project runs nothing
  }
  auto& projects = context_.projects();
  offThread(
      this,
      [&projects, p = *current, now = context_.clock().wallTimeUs()] {
        auto saved = projects.update(p, now);
        if (saved.archived) {
          projects.close(saved.id);
        }
        return saved;
      },
      [this](ProjectInfo p) { projectChanged(p); },
      [this](const QString& e) { window_->showNotice(tr("Project not saved: %1").arg(e), 15000); });
}

void Shell::projectChanged(const ProjectInfo& p) {
  refreshProjects();
  if (!active_ || active_->info.id != p.id) {
    return;
  }
  active_->info = p;
  context_.applyProjectPolicy(p);
  if (auto* m = context_.agentManager(p.id)) {
    m->setProject(p);
    m->setToolFilter(projectToolFilter(p));
  }
  chat_->updateScope(projectToolContext(p), projectToolFilter(p), p.instructions);
  applyProjectSkills();
  window_->showProject(q(p.name));
  window_->showProjectTab(static_cast<ui::MainWindow::ProjectTab>(window_->projectTabs()->currentIndex()));
  window_->sidebar()->setActiveProject(q(p.id), q(p.name));
  refreshOverview();
}

void Shell::deleteProject(const QString& id) {
  if (active_ && q(active_->info.id) == id) {
    closeProject();
  }
  context_.stopAgents(id.toStdString());
  auto& projects = context_.projects();
  offThread(
      this,
      [&projects, id = id.toStdString()] {
        projects.close(id);
        return projects.store().moveToTrash(id);
      },
      [this](const fs::path& where) {
        refreshProjects();
        window_->showNotice(tr("Project moved to %1").arg(QString::fromStdU16String(where.u16string())), 15000);
      },
      [this](const QString& e) { window_->showNotice(tr("Project not deleted: %1").arg(e), 15000); });
}

void Shell::exportProject(const QString& id) {
  const auto project = context_.projects().store().find(id.toStdString());
  if (!project) {
    return;
  }
  auto* dlg = new QFileDialog(window_.get(), tr("Export project"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  dlg->setAcceptMode(QFileDialog::AcceptSave);
  dlg->setNameFilter(tr("Orchestra Desk project (*.odproj)"));
  dlg->setDefaultSuffix(QStringLiteral("odproj"));
  dlg->selectFile(QString::fromStdU16String(
      (project->exportsDir() / (core::projects::slugify(project->name) + ".odproj")).u16string()));
  connect(dlg, &QFileDialog::fileSelected, this, [this, id](const QString& file) {
    if (!file.isEmpty()) {
      exportProjectTo(id, file);
    }
  });
  dlg->open();
}

void Shell::exportProjectTo(const QString& id, const QString& file) {
  const auto project = context_.projects().store().find(id.toStdString());
  if (!project) {
    return;
  }
  infra::projects::ExportExtras extras;
  for (const auto& s : context_.config().effective()["mcp"].value("servers", json::array())) {
    const std::string name = s.value("name", "");
    if (std::find(project->mcpServers.begin(), project->mcpServers.end(), name) != project->mcpServers.end()) {
      extras.mcpServers[name] = s;
    }
  }
  for (const auto& name : project->skills) {
    if (const auto s = context_.skills().find(name)) {
      extras.skills[name] = s->dir;
    }
  }
  extras.appVersion = std::string(core::build::kVersion);
  extras.nowUs = context_.clock().wallTimeUs();
  auto& projects = context_.projects();
  offThread(
      this,
      [&projects, id = id.toStdString(), file = toPath(file), extras] {
        if (const auto s = projects.session(id)) {
          s->writer->flush();  // what was just written belongs in the export
        }
        projects.store().exportProject(id, file, extras);
        return file;
      },
      [this](const fs::path& f) {
        window_->showNotice(tr("Project exported to %1").arg(QString::fromStdU16String(f.u16string())), 15000);
        emit projectExported(QString::fromStdU16String(f.u16string()));
      },
      [this](const QString& e) { window_->showNotice(tr("Export failed: %1").arg(e), 15000); });
}

void Shell::importProject() {
  auto* dlg = new QFileDialog(window_.get(), tr("Import project"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  dlg->setFileMode(QFileDialog::ExistingFile);
  dlg->setNameFilter(tr("Orchestra Desk project (*.odproj)"));
  connect(dlg, &QFileDialog::fileSelected, this, [this](const QString& file) {
    if (!file.isEmpty()) {
      importProjectFrom(file);
    }
  });
  dlg->open();
}

void Shell::importProjectFrom(const QString& file) {
  auto& store = context_.projects().store();
  offThread(
      this, [&store, f = toPath(file), now = context_.clock().wallTimeUs()] { return store.importProject(f, now); },
      [this](ProjectInfo p) {
        refreshProjects();
        window_->showNotice(
            tr("Imported \"%1\". Its MCP servers and skills are off and untrusted until you approve them in the "
               "project settings.")
                .arg(q(p.name)),
            20000);
        emit projectImported(q(p.id));
      },
      [this](const QString& e) { window_->showNotice(tr("Import failed: %1").arg(e), 20000); });
}

void Shell::scheduleOverview() {
  if (active_ && !overviewTimer_->isActive()) {
    overviewTimer_->start();
  }
}

void Shell::refreshOverview() {
  if (!active_) {
    return;
  }
  auto* page = window_->overviewPage();
  const auto info = active_->info;
  const QStringList pending = prompter_->pendingSummaries();
  active_->reader->read(
      [writer = active_->writer.get(), id = info.id](infra::db::Database& db) {
        writer->flush();
        OverviewRead r;
        r.artifacts = infra::db::ArtifactRepository::list(db);
        infra::db::ActivityPageQuery query;
        query.projectId = id;
        query.limit = 2000;
        r.events = infra::db::ActivityRepository::page(db, query);
        return r;
      },
      page,
      [this, page, info, pending](OverviewRead r) {
        ui::ProjectOverviewData d;
        d.name = q(info.name);
        d.description = q(info.description);
        d.pendingPermissions = pending;
        d.maxAgents = info.limits.maxAgents;
        d.maxParallelTasks = info.limits.maxParallelTasks;
        d.maxTokensPerAgent = info.limits.maxTokensPerAgent;
        d.activeAgents = chat_->isGenerating() ? 1 : 0;  // the chat assistant (orchestrator)
        if (auto* m = context_.agentManager(info.id)) {
          d.activeAgents += static_cast<int>(m->activeAgents());
          d.runningTasks = static_cast<int>(m->runningTasks());
          d.schedulerHalted = m->schedulerHalted();
          for (const auto& a : m->agents()) {
            if (core::agents::isTerminal(a.state) && d.agents.size() >= 8) continue;
            d.agents << tr("%1 – %2").arg(q(a.name), q(std::string(core::agents::toString(a.state))));
          }
        }
        for (const auto& a : r.artifacts) {
          d.artifacts << tr("%1 · v%2").arg(q(a.name)).arg(a.currentVersion);
        }
        for (const auto& e : r.events) {
          if (e.type == core::events::EventType::ToolCall) {
            ++d.toolCalls;
          }
          if (e.type == core::events::EventType::Error || e.status == core::events::EventStatus::Error) {
            if (d.errors.size() < 6) {
              d.errors << QDateTime::fromMSecsSinceEpoch(e.wallTimeUs / 1000).toString(QStringLiteral("HH:mm")) +
                              QStringLiteral(" ") + q(e.summary);
            }
          }
          if (e.type == core::events::EventType::Message) {
            const auto out = json::parse(e.outputJson, nullptr, false);
            if (out.is_object()) {
              d.tokens += out.value("input_tokens", std::int64_t{0}) + out.value("output_tokens", std::int64_t{0});
            }
            d.runtimeSec += e.durationMs.value_or(0) / 1000;
          }
        }
        for (const auto& s : info.mcpServers) {
          d.mcpServers << q(s);
        }
        for (const auto& s : info.skills) {
          d.skills << q(s);
        }
        page->setData(d);
      },
      [this](const std::string& e) { context_.logger()->warn("overview: {}", e); });
}

void Shell::refreshArtifacts() {
  if (!active_) {
    return;
  }
  auto* page = window_->artifactsPage();
  active_->reader->read(
      [writer = active_->writer.get()](infra::db::Database& db) {
        writer->flush();
        return infra::db::ArtifactRepository::list(db);
      },
      page,
      [page](std::vector<infra::db::ArtifactInfo> list) {
        std::vector<ui::ArtifactRow> rows;
        for (const auto& a : list) {
          rows.push_back({q(a.id), q(a.name), a.currentVersion});
        }
        page->setArtifacts(rows);
      });
}

void Shell::loadArtifactVersions(const QString& id) {
  if (!active_) {
    return;
  }
  auto* page = window_->artifactsPage();
  active_->reader->read(
      [id = id.toStdString()](infra::db::Database& db) { return infra::db::ArtifactRepository::versions(db, id); },
      page,
      [page, id](std::vector<infra::db::ArtifactVersion> versions) {
        std::vector<ui::ArtifactVersionRow> rows;
        for (const auto& v : versions) {
          ui::ArtifactVersionRow r;
          r.version = v.version;
          r.author = q(v.author);
          r.created = QDateTime::fromMSecsSinceEpoch(v.createdUs / 1000).toString(QStringLiteral("yyyy-MM-dd HH:mm"));
          r.note = q(v.note);
          r.sha256 = q(v.sha256);
          r.parentVersion = v.parentVersion.value_or(0);
          for (const auto& p : v.provenance) {
            r.provenance << q(p.kind) + QStringLiteral(": ") + q(p.ref);
          }
          rows.push_back(std::move(r));
        }
        page->setVersions(id, rows);
      });
}

void Shell::fillProjectSettings() {
  if (!active_) {
    return;
  }
  const auto& p = active_->info;
  struct Imported {
    std::vector<std::tuple<std::string, std::string, bool>> skills;         // name, source, enabled
    std::vector<std::tuple<std::string, std::string, bool, bool>> servers;  // name, source, enabled, trusted
  };
  auto* page = window_->projectSettingsPage();
  active_->reader->read(
      [writer = active_->writer.get()](infra::db::Database& db) {
        writer->flush();
        Imported r;
        auto st = db.prepare("SELECT name, source, enabled FROM project_skills ORDER BY name");
        while (st.step()) {
          r.skills.emplace_back(st.text(0), st.text(1), st.int64(2) != 0);
        }
        auto ms = db.prepare("SELECT name, source, enabled, trusted FROM project_mcp_servers ORDER BY name");
        while (ms.step()) {
          r.servers.emplace_back(ms.text(0), ms.text(1), ms.int64(2) != 0, ms.int64(3) != 0);
        }
        return r;
      },
      page,
      [this, page, p](Imported imported) {
        ui::ProjectSettingsData d;
        d.id = q(p.id);
        d.name = q(p.name);
        d.description = q(p.description);
        d.instructions = q(p.instructions);
        d.defaultModel = q(p.defaultModel);
        d.folderPath = QString::fromStdU16String(p.dir.u16string());
        d.permissionTemplate = q(p.permissionTemplate);
        d.trustTaintedContext = p.trustTaintedContext;
        d.maxAgents = p.limits.maxAgents;
        d.maxParallelTasks = p.limits.maxParallelTasks;
        d.maxAgentDepth = p.limits.maxAgentDepth;
        d.maxToolCallsPerAgent = p.limits.maxToolCallsPerAgent;
        d.maxAgentMinutes = p.limits.maxAgentMinutes;
        d.maxTokensPerAgentK = static_cast<int>(p.limits.maxTokensPerAgent / 1000);
        d.toolCallsPerMinute = p.limits.toolCallsPerMinute;
        const auto has = [](const std::vector<std::string>& v, const std::string& x) {
          return std::find(v.begin(), v.end(), x) != v.end();
        };
        for (const auto& s : context_.skills().list()) {
          d.skills.push_back({q(s.name), has(p.skills, s.name), s.enabled ? QString() : tr("off in Skills"), true});
        }
        for (const auto& [name, source, enabled] : imported.skills) {
          if (context_.skills().find(name)) {
            continue;
          }
          d.skills.push_back({q(name), false,
                              tr("came with the project; review and install it from %1 in Skills")
                                  .arg(QString::fromStdU16String((p.skillsDir() / name).u16string())),
                              false});
        }
        std::set<std::string> global;
        for (const auto& s : context_.config().effective()["mcp"].value("servers", json::array())) {
          const std::string name = s.value("name", "");
          global.insert(name);
          d.mcpServers.push_back(
              {q(name), has(p.mcpServers, name), s.value("trusted", false) ? QString() : tr("untrusted"), true});
        }
        for (const auto& [name, source, enabled, trusted] : imported.servers) {
          if (global.contains(name)) {
            continue;
          }
          d.mcpServers.push_back({q(name), false, tr("came with the project: untrusted, off; tick to add it"), true});
        }
        for (const auto& f : p.folders) {
          d.folders << q(f);
        }
        page->setData(d);
      });
}

void Shell::saveProjectSettings(const ui::ProjectSettingsData& d) {
  auto current = context_.projects().store().find(d.id.toStdString());
  if (!current || d.name.isEmpty()) {
    window_->showNotice(tr("A project needs a name."));
    return;
  }
  ProjectInfo p = *current;
  p.name = d.name.toStdString();
  p.description = d.description.toStdString();
  p.instructions = d.instructions.toStdString();
  p.defaultModel = d.defaultModel.toStdString();
  if (d.permissionTemplate.toStdString() != p.permissionTemplate) {
    p.permissionTemplate = d.permissionTemplate.toStdString();
    p.rules = core::projects::templateRules(p.permissionTemplate);
  }
  p.trustTaintedContext = d.trustTaintedContext;
  p.limits.maxAgents = d.maxAgents;
  p.limits.maxParallelTasks = d.maxParallelTasks;
  p.limits.maxAgentDepth = d.maxAgentDepth;
  p.limits.maxToolCallsPerAgent = d.maxToolCallsPerAgent;
  p.limits.maxAgentMinutes = d.maxAgentMinutes;
  p.limits.maxTokensPerAgent = std::int64_t{d.maxTokensPerAgentK} * 1000;
  p.limits.toolCallsPerMinute = d.toolCallsPerMinute;
  p.skills.clear();
  for (const auto& s : d.skills) {
    if (s.enabled && s.checkable) {
      p.skills.push_back(s.name.toStdString());
    }
  }
  p.mcpServers.clear();
  auto servers = context_.config().effective()["mcp"].value("servers", json::array());
  std::vector<std::string> adopt;  // servers that came with the project and the user ticked
  for (const auto& s : d.mcpServers) {
    if (!s.enabled) {
      continue;
    }
    const std::string name = s.name.toStdString();
    p.mcpServers.push_back(name);
    const bool known = std::any_of(servers.begin(), servers.end(),
                                   [&](const json& e) { return e.value("name", std::string()) == name; });
    if (!known) {
      adopt.push_back(name);
    }
  }
  p.folders.clear();
  for (const auto& f : d.folders) {
    p.folders.push_back(f.toStdString());
  }

  auto& projects = context_.projects();
  offThread(
      this,
      [&projects, p, adopt, now = context_.clock().wallTimeUs()] {
        // Ticked imported servers become app servers: untrusted, so each call asks (spec 8.4, 9.2).
        std::vector<json> configs;
        if (!adopt.empty()) {
          auto s = projects.open(p.id);
          s->writer->flush();
          auto pdb = infra::db::Database::open(p.dbPath());
          for (const auto& name : adopt) {
            auto st = pdb.prepare("SELECT config_json FROM project_mcp_servers WHERE name = ?1");
            st.bind(1, name);
            if (st.step()) {
              auto config = json::parse(st.text(0), nullptr, false);
              if (config.is_object()) {
                config["name"] = name;
                config["trusted"] = false;
                config["enabled"] = true;
                configs.push_back(std::move(config));
                pdb.prepare("UPDATE project_mcp_servers SET enabled = 1 WHERE name = ?1").bind(1, name).run();
              }
            }
          }
        }
        return std::make_pair(projects.update(p, now), configs);
      },
      [this](std::pair<ProjectInfo, std::vector<json>> result) {
        if (!result.second.empty()) {
          auto all = context_.config().effective()["mcp"].value("servers", json::array());
          for (auto& c : result.second) {
            all.push_back(std::move(c));
          }
          setMcpServers(all);
          window_->showNotice(tr("Added %n MCP server(s) from the project as untrusted.", nullptr,
                                 static_cast<int>(result.second.size())));
        } else {
          window_->showNotice(tr("Project settings saved."));
        }
        projectChanged(result.first);
        fillProjectSettings();
      },
      [this](const QString& e) { window_->showNotice(tr("Project settings not saved: %1").arg(e), 15000); });
}

}  // namespace od::app
