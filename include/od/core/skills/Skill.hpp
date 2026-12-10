#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace od::core::skills {

// Semantic version (semver.org 2.0.0). Build metadata is ignored for ordering.
struct SemVer {
  int major = 0;
  int minor = 0;
  int patch = 0;
  std::string prerelease;
  [[nodiscard]] static std::optional<SemVer> parse(std::string_view text);
  [[nodiscard]] std::string toString() const;
  friend bool operator==(const SemVer& a, const SemVer& b) {
    return a.major == b.major && a.minor == b.minor && a.patch == b.patch && a.prerelease == b.prerelease;
  }
  friend bool operator<(const SemVer& a, const SemVer& b);
};

// Version ranges: "*", "1.2.3", "=1.2.3", ">=1.0.0", ">1", "<2.0.0", "<=", "^1.2.0", "~1.2.0", and space-separated
// conjunctions (">=1.0.0 <2.0.0"). Empty means any.
[[nodiscard]] bool satisfies(const SemVer& version, std::string_view range, std::string* error = nullptr);

struct SkillRequirement {
  std::string name;
  std::string range;  // empty = any version
};

struct SkillPermission {
  std::string permission;  // fs.read | fs.write | process.exec | network
  std::string scope;
};

// SKILL.md front matter (spec 7.1).
struct SkillManifest {
  std::string name;
  std::string description;
  std::string version = "0.0.0";
  std::string author;
  std::string license;
  std::vector<SkillRequirement> requires_;
  std::vector<SkillPermission> permissions;
  std::vector<std::string> runtimes;
  std::vector<std::string> mcpServers;
  std::vector<std::string> allowedTools;
  [[nodiscard]] bool declares(std::string_view permission) const;
  [[nodiscard]] nlohmann::json toJson() const;
};

struct ParsedSkill {
  SkillManifest manifest;
  std::string body;  // Markdown after the front matter
  std::vector<std::string> errors;
  std::vector<std::string> warnings;  // unknown keys, …
  [[nodiscard]] bool ok() const { return errors.empty(); }
};

// Parses SKILL.md text: "---" YAML front matter "---" then Markdown. Errors name the field and the reason.
[[nodiscard]] ParsedSkill parseSkillMd(std::string_view text);

struct SkillFile {
  std::string path;  // relative, '/'-separated
  std::uint64_t size = 0;
  std::string sha256;
  bool executable = false;
};

struct SkillLimits {
  std::uint64_t maxFileBytes = 10U * 1024U * 1024U;
  std::uint64_t maxTotalBytes = 50U * 1024U * 1024U;
  std::size_t maxFiles = 1000;
  std::uint64_t maxSkillMdBytes = 256U * 1024U;
};

// A skill folder checked on disk (spec 7.2 step 2).
struct SkillCheck {
  ParsedSkill skill;
  std::vector<SkillFile> files;
  std::string contentHash;  // SHA-256 over the sorted (path, file hash) list
  std::vector<std::string> errors;
  std::vector<std::string> warnings;
  [[nodiscard]] bool ok() const { return errors.empty() && skill.ok(); }
  [[nodiscard]] std::vector<std::string> allErrors() const;
};

// Reads and validates a skill folder: SKILL.md, sizes, symlinks (refused), binaries outside assets/ (warning).
[[nodiscard]] SkillCheck checkSkillDir(const std::filesystem::path& dir, const SkillLimits& limits = {});

// Hash of the files as they are now; differs from the installed hash when someone edited them.
[[nodiscard]] std::string hashSkillDir(const std::filesystem::path& dir);

// Dependency check over the enabled skills (spec 7.2 step 7): missing, disabled, wrong version, cycles.
struct SkillNode {
  std::string name;
  std::string version;
  bool enabled = true;
  std::vector<SkillRequirement> requires_;
};
[[nodiscard]] std::vector<std::string> checkDependencies(const std::vector<SkillNode>& skills);

}  // namespace od::core::skills
