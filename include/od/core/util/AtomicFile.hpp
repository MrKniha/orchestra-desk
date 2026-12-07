#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace od::core::util {

// Writes to a temp file in the same directory, then renames over the target (spec 11.7).
// Readers never see a partially written file. Throws std::filesystem::filesystem_error.
void writeFileAtomic(const std::filesystem::path& path, std::string_view content);

// nullopt when the file does not exist. Throws on other I/O errors.
[[nodiscard]] std::optional<std::string> readFile(const std::filesystem::path& path);

}  // namespace od::core::util
