#pragma once

#include <atomic>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "od/core/skills/Skill.hpp"

namespace od::infra::skills {

struct SkillOrigin {
  std::string kind;    // folder | zip | git
  std::string source;  // path or URL
  std::string commit;  // git only: the exact commit installed
};

// A skill unpacked into a staging folder, checked, waiting for the user's preview (spec 7.2 step 3).
struct StagedSkill {
  std::filesystem::path dir;
  core::skills::SkillCheck check;
  SkillOrigin origin;
  bool foreign = true;                 // from a ZIP or a git URL: third-party content
  std::vector<std::string> conflicts;  // same name+version installed with other content, dependency problems
};

struct InstalledVersion {
  std::string version;
  std::string hash;
  SkillOrigin origin;
  bool foreign = true;
  std::int64_t installedAtMs = 0;
  std::set<std::string> approvedScripts;  // "scripts/x.sh:<sha256>": first runs already confirmed
};

struct InstalledSkill {
  std::string name;
  std::string description;
  std::string activeVersion;
  bool enabled = false;
  bool changed = false;  // files differ from the installed hash: needs approval again
  std::map<std::string, InstalledVersion> versions;
  core::skills::SkillManifest manifest;  // of the active version
  std::filesystem::path dir;             // of the active version
};

struct ImportLimits {
  core::skills::SkillLimits files{};
  std::uint64_t maxZipBytes = 100U * 1024U * 1024U;
  std::uint64_t maxUnpackedBytes = 100U * 1024U * 1024U;
  std::size_t maxZipEntries = 2000;
};

// The skills library on disk: <root>/<name>/<version>/ plus index.json (spec 7.2). Thread-safe; does file I/O, so
// call it off the GUI thread.
class SkillStore {
 public:
  explicit SkillStore(std::filesystem::path root, ImportLimits limits = {});

  [[nodiscard]] const std::filesystem::path& root() const noexcept { return root_; }

  // Import into staging. Errors are in the result's check; a thrown std::runtime_error means nothing was staged.
  StagedSkill stageFolder(const std::filesystem::path& folder);
  StagedSkill stageZip(const std::filesystem::path& zip);
  // Clones without hooks or submodules, then checks out `ref` (tag, branch or commit; empty = default branch).
  StagedSkill stageGit(const std::string& url, const std::string& ref, const std::atomic<bool>* cancel = nullptr);
  void discard(const StagedSkill& staged);

  // Copies the staged files into the library, makes the version active and enabled. Throws on conflicts.
  InstalledSkill install(const StagedSkill& staged);

  [[nodiscard]] std::vector<InstalledSkill> list() const;
  [[nodiscard]] std::optional<InstalledSkill> find(const std::string& name) const;
  void setEnabled(const std::string& name, bool enabled);
  void setActiveVersion(const std::string& name, const std::string& version);  // switch or roll back
  void remove(const std::string& name, const std::string& version = {});       // empty version = all
  // Recomputes content hashes; skills edited outside the app become `changed` (and are not usable).
  std::vector<std::string> verify();
  void approveChanges(const std::string& name);  // accepts the files as they are now
  [[nodiscard]] bool scriptApproved(const std::string& name, const std::string& key) const;
  void approveScript(const std::string& name, const std::string& key);
  // Dependency problems of the enabled skills.
  [[nodiscard]] std::vector<std::string> dependencyProblems() const;

 private:
  struct Entry {
    std::string active;
    bool enabled = false;
    bool changed = false;
    std::map<std::string, InstalledVersion> versions;
    core::skills::SkillManifest manifest;  // of the active version, cached so listing does no file I/O
  };
  void load();
  void readManifest(const std::string& name, Entry& e) const;
  void save() const;
  [[nodiscard]] InstalledSkill view(const std::string& name, const Entry& e) const;
  [[nodiscard]] std::filesystem::path newStagingDir();
  StagedSkill finishStaging(std::filesystem::path dir, SkillOrigin origin, bool foreign);

  std::filesystem::path root_;
  ImportLimits limits_;
  mutable std::mutex mutex_;
  std::map<std::string, Entry> index_;
};

}  // namespace od::infra::skills
