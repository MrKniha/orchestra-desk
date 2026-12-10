// Fuzz target: update manifest parser and signed envelope (spec 14.5). Invariants: only std::runtime_error escapes,
// and an accepted manifest never offers an http URL or a malformed hash.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <string_view>

#include "od/core/update/Update.hpp"
#include "od/infra/updater/Updater.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const std::string_view text(reinterpret_cast<const char*>(data), size);
  try {
    const auto m = od::core::update::parseManifest(text);
    for (const auto& [platform, p] : m.packages) {
      if (p.url.rfind("https://", 0) != 0 || !od::core::update::isSha256Hex(p.sha256)) {
        std::abort();
      }
    }
    if (m.version < m.minimumVersion) {
      std::abort();
    }
  } catch (const std::runtime_error&) {
  }
  try {
    (void)od::infra::updater::openEnvelope(QByteArray(text.data(), static_cast<qsizetype>(size)), QByteArray(32, 'k'));
  } catch (const std::runtime_error&) {
  }
  return 0;
}
