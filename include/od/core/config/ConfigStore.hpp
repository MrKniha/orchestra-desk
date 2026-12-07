#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace od::core::config {

using EnvMap = std::map<std::string, std::string>;

// Layered configuration (spec 14.6):
//   built-in defaults < global config.json < project settings (M7) < ORCHESTRA_* env < CLI overrides.
// Every layer is validated against config.schema (JSON Schema draft-07). An invalid file is
// ignored as a whole; an invalid env/CLI override is skipped alone. Problems are returned as text.
// Not thread-safe: owned by one thread. load()/save() do file I/O: never call them on the GUI thread.
class ConfigStore {
 public:
  static constexpr int kCurrentVersion = 1;

  explicit ConfigStore(std::filesystem::path file);

  std::vector<std::string> load(const EnvMap& env = {}, const nlohmann::json& cliOverrides = nlohmann::json::object());

  [[nodiscard]] const nlohmann::json& effective() const noexcept { return effective_; }
  [[nodiscard]] const nlohmann::json& fileLayer() const noexcept { return file_; }

  template <typename T>
  [[nodiscard]] T get(std::string_view pointer) const {
    return effective_.at(nlohmann::json::json_pointer(std::string(pointer))).get<T>();
  }

  // Changes the global file layer in memory. Rejected (with errors) if the result is invalid.
  std::vector<std::string> set(std::string_view pointer, nlohmann::json value);

  // Writes the file layer atomically.
  void save() const;

  [[nodiscard]] static const nlohmann::json& defaults();
  [[nodiscard]] static const nlohmann::json& schema();
  // Upgrades an older config document to kCurrentVersion. Throws on a newer version.
  [[nodiscard]] static nlohmann::json migrate(nlohmann::json doc);
  // Validates a complete config document. Empty result = valid.
  [[nodiscard]] static std::vector<std::string> validate(const nlohmann::json& doc);
  // Maps ORCHESTRA_SECTION__SOME_KEY=value to {"/section/someKey": value}. Values are parsed as JSON when possible.
  [[nodiscard]] static std::vector<std::pair<std::string, nlohmann::json>> envOverrides(const EnvMap& env);
  [[nodiscard]] static EnvMap processEnvironment();

 private:
  void recompute();

  std::filesystem::path path_;
  nlohmann::json file_ = nlohmann::json::object();
  nlohmann::json overrides_ = nlohmann::json::object();  // env + CLI, already validated
  nlohmann::json effective_;
};

}  // namespace od::core::config
