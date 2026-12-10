#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "od/core/permissions/Permission.hpp"

namespace od::core::projects {

// Spec 9.6 defaults; each project may override them (settings "limits").
struct ProjectLimits {
  int maxAgents = 8;
  int maxParallelTasks = 4;
  int maxAgentDepth = 2;
  int maxToolCallsPerAgent = 200;
  int maxAgentMinutes = 30;
  std::int64_t maxTokensPerAgent = 500000;
  int toolCallsPerMinute = 60;

  [[nodiscard]] nlohmann::json toJson() const;
  // Missing or invalid keys keep the values of `base`.
  [[nodiscard]] static ProjectLimits fromJson(const nlohmann::json& j, const ProjectLimits& base);
  [[nodiscard]] static ProjectLimits fromJson(const nlohmann::json& j);
};

// Spec 9.1. Stored in the project's project.db (`meta` table); the app keeps an index of id -> folder.
struct ProjectInfo {
  std::string id;
  std::string name;
  std::string description;
  std::filesystem::path dir;
  std::int64_t createdUs = 0;
  std::int64_t updatedUs = 0;
  bool archived = false;
  std::string defaultModel;                        // empty = the app's active model
  std::string instructions;                        // project-level system context
  std::string permissionTemplate;                  // standard | read-only | ask-all
  nlohmann::json rules = nlohmann::json::array();  // project permission rules (same format as security.rules)
  bool trustTaintedContext = false;
  std::string handoffPreview = "when_permissions_expand";  // spec 10.2: always | when_permissions_expand | never
  ProjectLimits limits;
  std::vector<std::string> skills;      // global skills enabled in this project
  std::vector<std::string> mcpServers;  // global MCP servers enabled in this project
  std::vector<std::string> folders;     // extra working folders agents may use, besides workspace/

  [[nodiscard]] std::filesystem::path dbPath() const { return dir / "project.db"; }
  [[nodiscard]] std::filesystem::path workspace() const { return dir / "workspace"; }
  [[nodiscard]] std::filesystem::path artifactsDir() const { return dir / "artifacts"; }
  [[nodiscard]] std::filesystem::path skillsDir() const { return dir / "skills"; }
  [[nodiscard]] std::filesystem::path backupsDir() const { return dir / "backups"; }
  [[nodiscard]] std::filesystem::path exportsDir() const { return dir / "exports"; }

  // meta key -> value; `fromMeta` ignores unknown keys and keeps defaults for missing ones.
  [[nodiscard]] std::map<std::string, std::string> toMeta() const;
  [[nodiscard]] static ProjectInfo fromMeta(const std::map<std::string, std::string>& meta);
};

// Folder name for a project: lower-case ASCII letters, digits and '-', diacritics folded ("Účty 2026" ->
// "ucty-2026"). Never empty, at most 48 characters, never a reserved Windows device name.
[[nodiscard]] std::string slugify(std::string_view name);

// Permission rules for a wizard template (spec 9.1): "standard" (defaults: reads in the workspace, everything else
// asks), "read-only" (writes, deletes and commands are denied) or "ask-all" (even reads ask).
[[nodiscard]] nlohmann::json templateRules(std::string_view permissionTemplate);
[[nodiscard]] bool isKnownTemplate(std::string_view permissionTemplate);

// The project's rules as Project-scoped rules of the permission engine (they win over global rules).
[[nodiscard]] std::vector<permissions::Rule> projectRules(const ProjectInfo& project);

// MCP server config without secrets (spec 9.2 export): env and header values are dropped unless they are
// ${secret:NAME} references, and so are URL user names and passwords.
[[nodiscard]] nlohmann::json stripSecrets(const nlohmann::json& serverConfig);

// .odproj manifest (spec 9.2).
inline constexpr int kOdprojFormatVersion = 1;
struct OdprojManifest {
  int formatVersion = kOdprojFormatVersion;
  int schemaVersion = 0;
  std::string projectId;
  std::string name;
  std::string appVersion;
  std::int64_t exportedUs = 0;
  std::map<std::string, std::string> files;  // '/'-separated relative path -> SHA-256 hex

  [[nodiscard]] nlohmann::json toJson() const;
};
// Throws std::runtime_error with a readable reason when the manifest is malformed, from a newer format or lists
// unsafe paths. `maxSchema` is the newest project.db schema this build understands.
[[nodiscard]] OdprojManifest parseManifest(std::string_view text, int maxSchema);
// A relative '/'-separated path without "..", absolute parts, drive letters or backslashes.
[[nodiscard]] bool isSafeRelativePath(std::string_view path);

}  // namespace od::core::projects
