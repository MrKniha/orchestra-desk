#include "od/core/config/ConfigStore.hpp"

#include <cctype>
#include <cstdlib>
#include <stdexcept>

#include <nlohmann/json-schema.hpp>

#include "od/core/config/EmbeddedConfig.hpp"
#include "od/core/util/AtomicFile.hpp"

#if defined(_WIN32)
extern "C" __declspec(dllimport) char** _environ;  // NOLINT
#else
extern "C" char** environ;  // NOLINT
#endif

namespace od::core::config {
namespace {

using nlohmann::json;

class CollectingErrors final : public nlohmann::json_schema::basic_error_handler {
 public:
  void error(const json::json_pointer& ptr, const json& /*instance*/, const std::string& message) override {
    basic_error_handler::error(ptr, json{}, message);
    const auto where = ptr.to_string();
    errors.push_back((where.empty() ? "/" : where) + ": " + message);
  }
  std::vector<std::string> errors;
};

const nlohmann::json_schema::json_validator& validator() {
  static const nlohmann::json_schema::json_validator v = [] {
    nlohmann::json_schema::json_validator val;
    val.set_root_schema(ConfigStore::schema());
    return val;
  }();
  return v;
}

std::string snakeToCamel(std::string_view s) {
  std::string out;
  bool upper = false;
  for (const char c : s) {
    if (c == '_') {
      upper = !out.empty();
      continue;
    }
    const auto uc = static_cast<unsigned char>(c);
    out.push_back(static_cast<char>(upper ? std::toupper(uc) : std::tolower(uc)));
    upper = false;
  }
  return out;
}

}  // namespace

const json& ConfigStore::defaults() {
  static const json d = json::parse(embedded::kDefaults);
  return d;
}

const json& ConfigStore::schema() {
  static const json s = json::parse(embedded::kSchema);
  return s;
}

std::vector<std::string> ConfigStore::validate(const json& doc) {
  CollectingErrors errors;
  validator().validate(doc, errors);
  return std::move(errors.errors);
}

json ConfigStore::migrate(json doc) {
  if (!doc.is_object()) {
    throw std::invalid_argument("config root must be an object");
  }
  int version = doc.value("version", 0);
  if (version > kCurrentVersion) {
    throw std::invalid_argument("config version " + std::to_string(version) + " is newer than supported " +
                                std::to_string(kCurrentVersion));
  }
  // v0 -> v1: pre-release files had no version and kept the theme under "general".
  if (version == 0) {
    if (doc.contains("general") && doc["general"].is_object() && doc["general"].contains("theme")) {
      doc["appearance"]["theme"] = doc["general"]["theme"];
      doc["general"].erase("theme");
    }
    version = 1;
  }
  doc["version"] = version;
  return doc;
}

std::vector<std::pair<std::string, json>> ConfigStore::envOverrides(const EnvMap& env) {
  constexpr std::string_view kPrefix = "ORCHESTRA_";
  std::vector<std::pair<std::string, json>> out;
  for (const auto& [name, raw] : env) {
    if (!name.starts_with(kPrefix)) {
      continue;
    }
    std::string pointer;
    std::string_view rest = std::string_view(name).substr(kPrefix.size());
    while (!rest.empty()) {
      const auto sep = rest.find("__");
      pointer += "/" + snakeToCamel(rest.substr(0, sep));
      rest = sep == std::string_view::npos ? std::string_view{} : rest.substr(sep + 2);
    }
    json value = json::parse(raw, nullptr, /*allow_exceptions=*/false);
    if (value.is_discarded() || value.is_object() || value.is_array()) {
      value = raw;  // plain strings like "debug"
    }
    out.emplace_back(pointer, std::move(value));
  }
  return out;
}

EnvMap ConfigStore::processEnvironment() {
  EnvMap env;
#if defined(_WIN32)
  char** entries = _environ;
#else
  char** entries = environ;
#endif
  for (; entries != nullptr && *entries != nullptr; ++entries) {
    const std::string_view entry(*entries);
    const auto eq = entry.find('=');
    if (eq != std::string_view::npos && entry.starts_with("ORCHESTRA_")) {
      env.emplace(entry.substr(0, eq), entry.substr(eq + 1));
    }
  }
  return env;
}

ConfigStore::ConfigStore(std::filesystem::path file) : path_(std::move(file)) {
  recompute();
}

std::vector<std::string> ConfigStore::load(const EnvMap& env, const json& cliOverrides) {
  std::vector<std::string> problems;
  file_ = json::object();
  overrides_ = json::object();

  try {
    if (const auto text = util::readFile(path_)) {
      json doc = migrate(json::parse(*text));
      json merged = defaults();
      merged.merge_patch(doc);
      if (auto errs = validate(merged); errs.empty()) {
        file_ = std::move(doc);
      } else {
        problems.push_back(path_.string() + " is invalid and was ignored:");
        problems.insert(problems.end(), errs.begin(), errs.end());
      }
    }
  } catch (const std::exception& e) {
    problems.push_back(path_.string() + " could not be loaded: " + e.what());
  }

  auto tryOverride = [&](const std::string& pointer, const json& value, const std::string& origin) {
    json candidate = defaults();
    candidate.merge_patch(file_);
    candidate.merge_patch(overrides_);
    try {
      candidate[json::json_pointer(pointer)] = value;
    } catch (const std::exception& e) {
      problems.push_back(origin + ": " + e.what());
      return;
    }
    if (auto errs = validate(candidate); !errs.empty()) {
      problems.push_back(origin + " ignored: " + errs.front());
      return;
    }
    overrides_[json::json_pointer(pointer)] = value;
  };

  for (const auto& [pointer, value] : envOverrides(env)) {
    tryOverride(pointer, value, "env " + pointer);
  }
  if (cliOverrides.is_object() && !cliOverrides.empty()) {
    const json flat = cliOverrides.flatten();  // keep alive: items() is a view
    for (const auto& [pointer, value] : flat.items()) {
      tryOverride(pointer, value, "cli " + pointer);
    }
  }
  recompute();
  return problems;
}

std::vector<std::string> ConfigStore::set(std::string_view pointer, json value) {
  json candidateFile = file_;
  const json::json_pointer ptr{std::string(pointer)};
  try {
    candidateFile[ptr] = std::move(value);
  } catch (const std::exception& e) {
    return {std::string(pointer) + ": " + e.what()};
  }
  candidateFile["version"] = kCurrentVersion;
  json merged = defaults();
  merged.merge_patch(candidateFile);
  if (auto errs = validate(merged); !errs.empty()) {
    return errs;
  }
  file_ = std::move(candidateFile);
  recompute();
  return {};
}

void ConfigStore::save() const {
  json out = file_;
  out["version"] = kCurrentVersion;
  util::writeFileAtomic(path_, out.dump(2) + "\n");
}

void ConfigStore::recompute() {
  effective_ = defaults();
  effective_.merge_patch(file_);
  effective_.merge_patch(overrides_);
}

}  // namespace od::core::config
