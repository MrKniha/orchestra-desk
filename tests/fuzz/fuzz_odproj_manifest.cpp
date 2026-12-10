// Fuzz target: .odproj manifest parser (spec 9.2, 13.7). Invariants: only std::runtime_error is thrown, and an
// accepted manifest lists project.db and only safe relative paths with 64-character hashes.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <string_view>

#include "od/core/projects/Project.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const std::string_view text(reinterpret_cast<const char*>(data), size);
  try {
    const auto m = od::core::projects::parseManifest(text, 4);
    if (!m.files.contains("project.db") || m.schemaVersion < 1 || m.schemaVersion > 4) {
      std::abort();
    }
    for (const auto& [path, hash] : m.files) {
      if (!od::core::projects::isSafeRelativePath(path) || hash.size() != 64) {
        std::abort();
      }
    }
    (void)od::core::projects::stripSecrets(m.toJson());
  } catch (const std::runtime_error&) {
  }
  return 0;
}
