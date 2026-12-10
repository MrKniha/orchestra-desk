#include "od/core/projects/Project.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <stdexcept>

#include <QString>

namespace od::core::projects {
namespace {

using nlohmann::json;

template <typename T>
T valueOr(const json& j, const char* key, T fallback) {
  const auto it = j.find(key);
  if (it == j.end()) {
    return fallback;
  }
  if constexpr (std::is_integral_v<T>) {
    if (!it->is_number_integer() || it->get<std::int64_t>() < 0) {
      return fallback;
    }
  }
  return it->get<T>();
}

std::vector<std::string> stringList(const std::string& text) {
  std::vector<std::string> out;
  const json j = json::parse(text, nullptr, false);
  if (j.is_array()) {
    for (const auto& e : j) {
      if (e.is_string()) {
        out.push_back(e.get<std::string>());
      }
    }
  }
  return out;
}

bool isSecretRef(const json& v) {
  if (!v.is_string()) {
    return false;
  }
  const auto& s = v.get_ref<const std::string&>();
  return s.starts_with("${secret:") && s.ends_with("}") && s.find('}') == s.size() - 1;
}

}  // namespace

json ProjectLimits::toJson() const {
  return {{"maxAgents", maxAgents},
          {"maxParallelTasks", maxParallelTasks},
          {"maxAgentDepth", maxAgentDepth},
          {"maxToolCallsPerAgent", maxToolCallsPerAgent},
          {"maxAgentMinutes", maxAgentMinutes},
          {"maxTokensPerAgent", maxTokensPerAgent},
          {"toolCallsPerMinute", toolCallsPerMinute}};
}

ProjectLimits ProjectLimits::fromJson(const json& j) {
  return fromJson(j, ProjectLimits{});
}

ProjectLimits ProjectLimits::fromJson(const json& j, const ProjectLimits& base) {
  if (!j.is_object()) {
    return base;
  }
  ProjectLimits l;
  l.maxAgents = valueOr(j, "maxAgents", base.maxAgents);
  l.maxParallelTasks = valueOr(j, "maxParallelTasks", base.maxParallelTasks);
  l.maxAgentDepth = valueOr(j, "maxAgentDepth", base.maxAgentDepth);
  l.maxToolCallsPerAgent = valueOr(j, "maxToolCallsPerAgent", base.maxToolCallsPerAgent);
  l.maxAgentMinutes = valueOr(j, "maxAgentMinutes", base.maxAgentMinutes);
  l.maxTokensPerAgent = valueOr(j, "maxTokensPerAgent", base.maxTokensPerAgent);
  l.toolCallsPerMinute = valueOr(j, "toolCallsPerMinute", base.toolCallsPerMinute);
  return l;
}

std::map<std::string, std::string> ProjectInfo::toMeta() const {
  return {{"project_id", id},
          {"name", name},
          {"description", description},
          {"created_us", std::to_string(createdUs)},
          {"updated_us", std::to_string(updatedUs)},
          {"status", archived ? "archived" : "active"},
          {"default_model", defaultModel},
          {"instructions", instructions},
          {"permission_template", permissionTemplate},
          {"rules", rules.dump()},
          {"trust_tainted_context", trustTaintedContext ? "1" : "0"},
          {"handoff_preview", handoffPreview},
          {"limits", limits.toJson().dump()},
          {"skills", json(skills).dump()},
          {"mcp_servers", json(mcpServers).dump()},
          {"folders", json(folders).dump()}};
}

ProjectInfo ProjectInfo::fromMeta(const std::map<std::string, std::string>& meta) {
  const auto get = [&](const char* key) {
    const auto it = meta.find(key);
    return it == meta.end() ? std::string() : it->second;
  };
  const auto number = [&](const char* key) -> std::int64_t {
    try {
      return std::stoll(get(key));
    } catch (const std::exception&) {
      return 0;
    }
  };
  ProjectInfo p;
  p.id = get("project_id");
  p.name = get("name");
  p.description = get("description");
  p.createdUs = number("created_us");
  p.updatedUs = number("updated_us");
  p.archived = get("status") == "archived";
  p.defaultModel = get("default_model");
  p.instructions = get("instructions");
  p.permissionTemplate = get("permission_template");
  if (p.permissionTemplate.empty()) {
    p.permissionTemplate = "standard";
  }
  if (const json r = json::parse(get("rules"), nullptr, false); r.is_array()) {
    p.rules = r;
  }
  p.trustTaintedContext = get("trust_tainted_context") == "1";
  if (const auto preview = get("handoff_preview"); preview == "always" || preview == "never") {
    p.handoffPreview = preview;
  }
  p.limits = ProjectLimits::fromJson(json::parse(get("limits"), nullptr, false));
  p.skills = stringList(get("skills"));
  p.mcpServers = stringList(get("mcp_servers"));
  p.folders = stringList(get("folders"));
  return p;
}

std::string slugify(std::string_view name) {
  const QString decomposed =
      QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size())).normalized(QString::NormalizationForm_KD);
  std::string out;
  bool dash = false;
  for (const QChar c : decomposed) {
    const char16_t u = c.unicode();
    if ((u >= 'a' && u <= 'z') || (u >= '0' && u <= '9')) {
      out += static_cast<char>(u);
      dash = false;
    } else if (u >= 'A' && u <= 'Z') {
      out += static_cast<char>(u - 'A' + 'a');
      dash = false;
    } else if (c.category() == QChar::Mark_NonSpacing) {
      continue;  // the accent of a decomposed letter
    } else if (!dash && !out.empty()) {
      out += '-';
      dash = true;
    }
    if (out.size() >= 48) {
      break;
    }
  }
  while (!out.empty() && out.back() == '-') {
    out.pop_back();
  }
  static constexpr std::array kReserved{"con",  "prn",  "aux",  "nul",  "com1", "com2", "com3", "com4",
                                        "com5", "com6", "com7", "com8", "com9", "lpt1", "lpt2", "lpt3",
                                        "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9"};
  if (out.empty() || std::find(kReserved.begin(), kReserved.end(), out) != kReserved.end()) {
    out = "project" + (out.empty() ? std::string() : "-" + out);
  }
  return out;
}

bool isKnownTemplate(std::string_view t) {
  return t == "standard" || t == "read-only" || t == "ask-all";
}

json templateRules(std::string_view t) {
  if (t == "read-only") {
    json rules = json::array();
    for (const char* risk : {"write", "delete", "execute", "external_side_effect"}) {
      rules.push_back({{"id", std::string("template read-only: no ") + risk}, {"risk", risk}, {"decision", "deny"}});
    }
    return rules;
  }
  if (t == "ask-all") {
    return json::array({{{"id", "template ask-all"}, {"decision", "ask"}}});
  }
  return json::array();
}

std::vector<permissions::Rule> projectRules(const ProjectInfo& project) {
  auto rules = permissions::globalRulesFromJson(project.rules);
  for (auto& r : rules) {
    r.scope = permissions::Scope::Project;
    r.scopeId = project.id;
    r.id = "project " + r.id;
  }
  return rules;
}

json stripSecrets(const json& server) {
  json out = server;
  for (const char* key : {"env", "headers"}) {
    if (const auto it = out.find(key); it != out.end() && it->is_object()) {
      json kept = json::object();
      for (const auto& [k, v] : it->items()) {
        kept[k] = isSecretRef(v) ? v : json("");
      }
      *it = kept;
    }
  }
  if (const auto it = out.find("url"); it != out.end() && it->is_string()) {
    auto url = it->get<std::string>();
    const auto scheme = url.find("://");
    const auto at = url.find('@', scheme == std::string::npos ? 0 : scheme + 3);
    const auto slash = url.find('/', scheme == std::string::npos ? 0 : scheme + 3);
    if (scheme != std::string::npos && at != std::string::npos && (slash == std::string::npos || at < slash)) {
      url.erase(scheme + 3, at + 1 - (scheme + 3));
      *it = url;
    }
  }
  return out;
}

bool isSafeRelativePath(std::string_view path) {
  if (path.empty() || path.size() > 1024 || path.front() == '/' || path.find('\\') != std::string_view::npos ||
      path.find(':') != std::string_view::npos || path.find('\0') != std::string_view::npos) {
    return false;
  }
  std::size_t start = 0;
  while (start <= path.size()) {
    const auto slash = path.find('/', start);
    const auto part = path.substr(start, slash == std::string_view::npos ? std::string_view::npos : slash - start);
    if (part.empty() || part == "." || part == "..") {
      return false;
    }
    if (slash == std::string_view::npos) {
      break;
    }
    start = slash + 1;
  }
  return true;
}

json OdprojManifest::toJson() const {
  return {{"format", "odproj"},
          {"formatVersion", formatVersion},
          {"schemaVersion", schemaVersion},
          {"projectId", projectId},
          {"name", name},
          {"appVersion", appVersion},
          {"exportedUs", exportedUs},
          {"files", files}};
}

OdprojManifest parseManifest(std::string_view text, int maxSchema) {
  const json j = json::parse(text, nullptr, false);
  if (!j.is_object() || !j.contains("format") || j["format"] != "odproj") {
    throw std::runtime_error("manifest.json is not an Orchestra Desk project manifest");
  }
  OdprojManifest m;
  const auto integer = [&](const char* key) {
    const auto it = j.find(key);
    if (it == j.end() || !it->is_number_integer()) {
      throw std::runtime_error(std::string("manifest.json: missing or invalid ") + key);
    }
    return it->get<std::int64_t>();
  };
  const auto str = [&](const char* key) {
    const auto it = j.find(key);
    if (it == j.end() || !it->is_string()) {
      throw std::runtime_error(std::string("manifest.json: missing or invalid ") + key);
    }
    return it->get<std::string>();
  };
  const auto format = integer("formatVersion");
  if (format < 1 || format > kOdprojFormatVersion) {
    throw std::runtime_error("the project was exported by a newer version (format " + std::to_string(format) + ")");
  }
  m.formatVersion = static_cast<int>(format);
  const auto schema = integer("schemaVersion");
  if (schema < 1 || schema > maxSchema) {
    throw std::runtime_error("the project database is from a newer version (schema " + std::to_string(schema) + ")");
  }
  m.schemaVersion = static_cast<int>(schema);
  m.projectId = str("projectId");
  m.name = str("name");
  if (const auto it = j.find("appVersion"); it != j.end() && it->is_string()) {
    m.appVersion = it->get<std::string>();
  }
  m.exportedUs = j.contains("exportedUs") ? integer("exportedUs") : 0;
  if (m.projectId.empty() || m.projectId.size() > 64 ||
      !std::all_of(m.projectId.begin(), m.projectId.end(),
                   [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '-'; })) {
    throw std::runtime_error("manifest.json: invalid projectId");
  }
  const auto files = j.find("files");
  if (files == j.end() || !files->is_object()) {
    throw std::runtime_error("manifest.json: missing file list");
  }
  for (const auto& [path, hash] : files->items()) {
    if (!isSafeRelativePath(path)) {
      throw std::runtime_error("manifest.json: unsafe path " + path);
    }
    if (!hash.is_string() || hash.get_ref<const std::string&>().size() != 64) {
      throw std::runtime_error("manifest.json: invalid hash for " + path);
    }
    m.files[path] = hash.get<std::string>();
  }
  if (!m.files.contains("project.db")) {
    throw std::runtime_error("manifest.json: project.db is missing");
  }
  return m;
}

}  // namespace od::core::projects
