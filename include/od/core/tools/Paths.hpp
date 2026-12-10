#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace od::core::tools {

struct ResolvedPath {
  std::filesystem::path path;  // absolute, symlinks resolved
  std::string generic;         // '/'-separated form that permission rules match
};

// Resolves a path a tool asked for (spec 11.7): relative paths start at the first root; ".." segments, NUL bytes
// and dangling symlinks are rejected; the result, after resolving symlinks, must lie under one of the roots.
// Returns nullopt and sets `error` otherwise.
[[nodiscard]] std::optional<ResolvedPath> resolveInside(const std::vector<std::filesystem::path>& roots,
                                                        std::string_view requested, std::string& error);

// Copies `file` into `backupDir` under a unique, timestamped name before it is overwritten or deleted.
// Returns the backup path; throws std::filesystem::filesystem_error on I/O failure.
std::filesystem::path backupFile(const std::filesystem::path& file, const std::filesystem::path& backupDir);

}  // namespace od::core::tools
