#include "od/core/skills/Skill.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <fstream>
#include <functional>
#include <set>
#include <sstream>

#include <nlohmann/json-schema.hpp>
#include <yaml-cpp/yaml.h>

#include <QCryptographicHash>

#include "od/core/skills/EmbeddedSkillSchema.hpp"

namespace od::core::skills {
namespace {

using nlohmann::json;
namespace fs = std::filesystem;

std::optional<int> number(std::string_view s) {
  if (s.empty() || (s.size() > 1 && s[0] == '0')) {
    return std::nullopt;
  }
  int v = 0;
  const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
  if (ec != std::errc() || p != s.data() + s.size()) {
    return std::nullopt;
  }
  return v;
}

// Every YAML scalar becomes a JSON string: the schema decides what is valid, not YAML's type guessing.
json toJson(const YAML::Node& n, int depth = 0) {
  if (depth > 16) {
    throw std::runtime_error("front matter nests too deep");
  }
  switch (n.Type()) {
    case YAML::NodeType::Scalar:
      return n.Scalar();
    case YAML::NodeType::Sequence: {
      json a = json::array();
      for (const auto& e : n) {
        a.push_back(toJson(e, depth + 1));
      }
      return a;
    }
    case YAML::NodeType::Map: {
      json o = json::object();
      for (const auto& kv : n) {
        o[kv.first.as<std::string>()] = toJson(kv.second, depth + 1);
      }
      return o;
    }
    default:
      return nullptr;
  }
}

class Errors final : public nlohmann::json_schema::basic_error_handler {
 public:
  void error(const json::json_pointer& ptr, const json& /*instance*/, const std::string& message) override {
    basic_error_handler::error(ptr, json{}, message);
    auto where = ptr.to_string();
    if (!where.empty() && where[0] == '/') {
      where.erase(0, 1);
    }
    list.push_back((where.empty() ? std::string("front matter") : where) + ": " + message);
  }
  std::vector<std::string> list;
};

const nlohmann::json_schema::json_validator& validator() {
  static const nlohmann::json_schema::json_validator v = [] {
    nlohmann::json_schema::json_validator val;
    val.set_root_schema(json::parse(embedded::kSkillSchema));
    return val;
  }();
  return v;
}

std::string hashBytes(const QByteArray& bytes) {
  return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex().toStdString();
}

std::string hashFile(const fs::path& p, bool& binary) {
  QCryptographicHash h(QCryptographicHash::Sha256);
  std::ifstream in(p, std::ios::binary);
  char buf[64 * 1024];
  bool first = true;
  binary = false;
  while (in) {
    in.read(buf, sizeof buf);
    const auto n = in.gcount();
    if (n <= 0) {
      break;
    }
    if (first) {
      binary =
          std::find(buf, buf + std::min<std::streamsize>(n, 8000), '\0') != buf + std::min<std::streamsize>(n, 8000);
      first = false;
    }
    h.addData(QByteArrayView(buf, static_cast<qsizetype>(n)));
  }
  return h.result().toHex().toStdString();
}

std::string relPath(const fs::path& p, const fs::path& base) {
  return p.lexically_relative(base).generic_string();
}

}  // namespace

std::optional<SemVer> SemVer::parse(std::string_view text) {
  if (const auto plus = text.find('+'); plus != std::string_view::npos) {
    text = text.substr(0, plus);
  }
  SemVer v;
  if (const auto dash = text.find('-'); dash != std::string_view::npos) {
    v.prerelease = std::string(text.substr(dash + 1));
    text = text.substr(0, dash);
    if (v.prerelease.empty()) {
      return std::nullopt;
    }
  }
  std::array<int, 3> parts{};
  for (int i = 0; i < 3; ++i) {
    const auto dot = text.find('.');
    const auto part = i < 2 ? text.substr(0, dot) : text;
    if (i < 2 && dot == std::string_view::npos) {
      return std::nullopt;
    }
    const auto n = number(part);
    if (!n) {
      return std::nullopt;
    }
    parts[static_cast<std::size_t>(i)] = *n;
    if (i < 2) {
      text = text.substr(dot + 1);
    }
  }
  v.major = parts[0];
  v.minor = parts[1];
  v.patch = parts[2];
  return v;
}

std::string SemVer::toString() const {
  auto s = std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(patch);
  return prerelease.empty() ? s : s + "-" + prerelease;
}

bool operator<(const SemVer& a, const SemVer& b) {
  if (a.major != b.major) {
    return a.major < b.major;
  }
  if (a.minor != b.minor) {
    return a.minor < b.minor;
  }
  if (a.patch != b.patch) {
    return a.patch < b.patch;
  }
  // A pre-release sorts before its release; pre-releases compare as text (good enough for skills).
  if (a.prerelease.empty() != b.prerelease.empty()) {
    return !a.prerelease.empty();
  }
  return a.prerelease < b.prerelease;
}

bool satisfies(const SemVer& v, std::string_view range, std::string* error) {
  std::istringstream words{std::string(range)};
  std::string w;
  while (words >> w) {
    if (w == "*" || w == "x") {
      continue;
    }
    std::string op;
    while (!w.empty() && (w[0] == '>' || w[0] == '<' || w[0] == '=' || w[0] == '^' || w[0] == '~')) {
      op += w[0];
      w.erase(0, 1);
    }
    // Partial versions ("1", "1.2") are filled with zeros.
    auto filled = w;
    const auto dots = std::count(filled.begin(), filled.end(), '.');
    for (auto i = dots; i < 2; ++i) {
      filled += ".0";
    }
    const auto b = SemVer::parse(filled);
    if (!b) {
      if (error != nullptr) {
        *error = "invalid version range '" + std::string(range) + "'";
      }
      return false;
    }
    bool ok = false;
    if (op.empty() || op == "=") {
      ok = v == *b;
    } else if (op == ">=") {
      ok = !(v < *b);
    } else if (op == ">") {
      ok = *b < v;
    } else if (op == "<=") {
      ok = !(*b < v);
    } else if (op == "<") {
      ok = v < *b;
    } else if (op == "^") {
      SemVer upper{b->major + 1, 0, 0, {}};
      if (b->major == 0) {
        upper = b->minor == 0 ? SemVer{0, 0, b->patch + 1, {}} : SemVer{0, b->minor + 1, 0, {}};
      }
      ok = !(v < *b) && v < upper;
    } else if (op == "~") {
      ok = !(v < *b) && v < SemVer{b->major, b->minor + 1, 0, {}};
    } else {
      if (error != nullptr) {
        *error = "unknown operator '" + op + "' in '" + std::string(range) + "'";
      }
      return false;
    }
    if (!ok) {
      return false;
    }
  }
  return true;
}

bool SkillManifest::declares(std::string_view permission) const {
  return std::any_of(permissions.begin(), permissions.end(),
                     [&](const SkillPermission& p) { return p.permission == permission; });
}

json SkillManifest::toJson() const {
  json req = json::array();
  for (const auto& r : requires_) {
    req.push_back({{"name", r.name}, {"version", r.range}});
  }
  json perms = json::array();
  for (const auto& p : permissions) {
    perms.push_back({{"permission", p.permission}, {"scope", p.scope}});
  }
  return {{"name", name},
          {"description", description},
          {"version", version},
          {"author", author},
          {"license", license},
          {"requires", req},
          {"permissions", perms},
          {"runtimes", runtimes},
          {"mcp_servers", mcpServers},
          {"allowed-tools", allowedTools}};
}

ParsedSkill parseSkillMd(std::string_view text) {
  ParsedSkill out;
  if (text.starts_with("\xEF\xBB\xBF")) {
    text.remove_prefix(3);
  }
  std::string normalized(text);
  normalized.erase(std::remove(normalized.begin(), normalized.end(), '\r'), normalized.end());
  if (!normalized.starts_with("---\n")) {
    out.errors.emplace_back("SKILL.md must start with a '---' line that opens the YAML front matter");
    return out;
  }
  const auto end = normalized.find("\n---", 3);
  if (end == std::string::npos) {
    out.errors.emplace_back("the YAML front matter is not closed by a '---' line");
    return out;
  }
  const auto yaml = normalized.substr(4, end - 3);
  auto bodyStart = normalized.find('\n', end + 1);
  out.body = bodyStart == std::string::npos ? std::string() : normalized.substr(bodyStart + 1);

  json fm;
  try {
    const auto node = YAML::Load(yaml);
    if (!node.IsMap()) {
      out.errors.emplace_back("the front matter must be a YAML mapping (key: value lines)");
      return out;
    }
    fm = toJson(node);
  } catch (const YAML::Exception& e) {
    out.errors.push_back("invalid YAML in the front matter (line " + std::to_string(e.mark.line + 1) + "): " + e.msg);
    return out;
  } catch (const std::exception& e) {
    out.errors.push_back(std::string("invalid front matter: ") + e.what());
    return out;
  }

  static const std::set<std::string> kKnown = {"name",     "description", "version",  "author",      "license",
                                               "requires", "permissions", "runtimes", "mcp_servers", "allowed-tools"};
  for (const auto& [k, v] : fm.items()) {
    if (kKnown.count(k) == 0) {
      out.warnings.push_back("unknown front matter key '" + k + "' is ignored");
    }
  }
  Errors errors;
  validator().validate(fm, errors);
  out.errors = std::move(errors.list);
  if (!out.errors.empty()) {
    return out;
  }
  auto& m = out.manifest;
  m.name = fm.value("name", std::string());
  m.description = fm.value("description", std::string());
  m.version = fm.value("version", std::string("0.0.0"));
  m.author = fm.value("author", std::string());
  m.license = fm.value("license", std::string());
  for (const auto& r : fm.value("requires", json::array())) {
    if (r.is_string()) {
      // "other-skill" or "other-skill@^1.2"
      const auto s = r.get<std::string>();
      const auto at = s.find('@');
      m.requires_.push_back({s.substr(0, at), at == std::string::npos ? std::string() : s.substr(at + 1)});
    } else {
      m.requires_.push_back({r.value("name", std::string()), r.value("version", std::string())});
    }
  }
  for (const auto& p : fm.value("permissions", json::array())) {
    if (p.is_string()) {
      m.permissions.push_back({p.get<std::string>(), {}});
    } else {
      m.permissions.push_back({p.value("permission", std::string()), p.value("scope", std::string())});
    }
  }
  for (const auto& r : fm.value("runtimes", json::array())) {
    m.runtimes.push_back(r.get<std::string>());
  }
  for (const auto& r : fm.value("mcp_servers", json::array())) {
    m.mcpServers.push_back(r.get<std::string>());
  }
  const auto tools = fm.value("allowed-tools", json());
  if (tools.is_string()) {
    std::istringstream in(tools.get<std::string>());
    std::string t;
    while (in >> t) {
      m.allowedTools.push_back(t);
    }
  } else if (tools.is_array()) {
    for (const auto& t : tools) {
      m.allowedTools.push_back(t.get<std::string>());
    }
  }
  for (const auto& r : m.requires_) {
    std::string error;
    if (!r.range.empty() && !satisfies(SemVer{}, r.range, &error) && !error.empty()) {
      out.errors.push_back("requires/" + r.name + ": " + error);
    }
  }
  return out;
}

std::vector<std::string> SkillCheck::allErrors() const {
  auto all = skill.errors;
  all.insert(all.end(), errors.begin(), errors.end());
  return all;
}

SkillCheck checkSkillDir(const fs::path& dir, const SkillLimits& limits) {
  SkillCheck c;
  std::error_code ec;
  if (!fs::is_directory(dir, ec)) {
    c.errors.push_back("not a folder: " + dir.string());
    return c;
  }
  const auto skillMd = dir / "SKILL.md";
  if (!fs::is_regular_file(skillMd, ec)) {
    c.errors.emplace_back("SKILL.md is missing");
    return c;
  }
  if (fs::file_size(skillMd, ec) > limits.maxSkillMdBytes) {
    c.errors.push_back("SKILL.md is larger than " + std::to_string(limits.maxSkillMdBytes / 1024) + " KiB");
    return c;
  }
  std::ifstream in(skillMd, std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  c.skill = parseSkillMd(text);

  std::uint64_t total = 0;
  for (fs::recursive_directory_iterator it(dir, fs::directory_options::none, ec), end; it != end; it.increment(ec)) {
    if (ec) {
      c.errors.push_back("cannot read the folder: " + ec.message());
      break;
    }
    const auto rel = relPath(it->path(), dir);
    if (it->is_symlink()) {
      c.errors.push_back(rel + ": symbolic links are not allowed in skills");
      it.disable_recursion_pending();
      continue;
    }
    if (!it->is_regular_file()) {
      continue;
    }
    if (rel.starts_with(".git/") || rel == ".git") {
      continue;
    }
    SkillFile f;
    f.path = rel;
    f.size = it->file_size();
    total += f.size;
    if (f.size > limits.maxFileBytes) {
      c.errors.push_back(rel + ": larger than " + std::to_string(limits.maxFileBytes / (1024 * 1024)) + " MiB");
      continue;
    }
    bool binary = false;
    f.sha256 = hashFile(it->path(), binary);
#if !defined(_WIN32)
    const auto perms = it->status().permissions();
    f.executable = (perms & fs::perms::owner_exec) != fs::perms::none;
#endif
    if (binary && !rel.starts_with("assets/")) {
      c.warnings.push_back(rel + ": binary file outside assets/");
    }
    c.files.push_back(std::move(f));
    if (c.files.size() > limits.maxFiles) {
      c.errors.push_back("more than " + std::to_string(limits.maxFiles) + " files");
      break;
    }
  }
  if (total > limits.maxTotalBytes) {
    c.errors.push_back("the skill is larger than " + std::to_string(limits.maxTotalBytes / (1024 * 1024)) + " MiB");
  }
  std::sort(c.files.begin(), c.files.end(), [](const SkillFile& a, const SkillFile& b) { return a.path < b.path; });
  std::string list;
  for (const auto& f : c.files) {
    list += f.path + '\0' + f.sha256 + '\n';
  }
  c.contentHash = hashBytes(QByteArray::fromStdString(list));
  c.warnings.insert(c.warnings.end(), c.skill.warnings.begin(), c.skill.warnings.end());
  return c;
}

std::string hashSkillDir(const fs::path& dir) {
  SkillLimits unlimited;
  unlimited.maxFileBytes = UINT64_MAX;
  unlimited.maxTotalBytes = UINT64_MAX;
  unlimited.maxFiles = SIZE_MAX;
  unlimited.maxSkillMdBytes = UINT64_MAX;
  return checkSkillDir(dir, unlimited).contentHash;
}

std::vector<std::string> checkDependencies(const std::vector<SkillNode>& skills) {
  std::vector<std::string> errors;
  std::map<std::string, const SkillNode*> byName;
  for (const auto& s : skills) {
    byName[s.name] = &s;
  }
  for (const auto& s : skills) {
    if (!s.enabled) {
      continue;
    }
    for (const auto& r : s.requires_) {
      const auto it = byName.find(r.name);
      if (it == byName.end()) {
        errors.push_back(s.name + " requires " + r.name + ", which is not installed");
        continue;
      }
      if (!it->second->enabled) {
        errors.push_back(s.name + " requires " + r.name + ", which is disabled");
      }
      const auto v = SemVer::parse(it->second->version);
      if (!r.range.empty() && (!v || !satisfies(*v, r.range))) {
        errors.push_back(s.name + " requires " + r.name + " " + r.range + ", installed is " + it->second->version);
      }
    }
  }
  // Cycles: depth-first search with colors.
  std::map<std::string, int> color;  // 0 white, 1 grey, 2 black
  std::vector<std::string> stack;
  std::function<void(const std::string&)> visit = [&](const std::string& name) {
    color[name] = 1;
    stack.push_back(name);
    const auto it = byName.find(name);
    if (it != byName.end()) {
      for (const auto& r : it->second->requires_) {
        if (byName.count(r.name) == 0) {
          continue;
        }
        if (color[r.name] == 1) {
          std::string cycle;
          const auto from = std::find(stack.begin(), stack.end(), r.name);
          for (auto s = from; s != stack.end(); ++s) {
            cycle += *s + " → ";
          }
          errors.push_back("dependency cycle: " + cycle + r.name);
        } else if (color[r.name] == 0) {
          visit(r.name);
        }
      }
    }
    stack.pop_back();
    color[name] = 2;
  };
  for (const auto& s : skills) {
    if (color[s.name] == 0) {
      visit(s.name);
    }
  }
  return errors;
}

}  // namespace od::core::skills
