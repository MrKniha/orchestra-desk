#include "od/core/tools/Paths.hpp"

#include <algorithm>
#include <chrono>
#include <system_error>

namespace od::core::tools {
namespace fs = std::filesystem;
namespace {

bool isUnderPath(const fs::path& p, const fs::path& root) {
  auto r = root.begin();
  auto x = p.begin();
  for (; r != root.end(); ++r, ++x) {
    if (r->empty()) {
      continue;  // trailing separator
    }
    if (x == p.end() || *x != *r) {
      return false;
    }
  }
  return true;
}

}  // namespace

std::optional<ResolvedPath> resolveInside(const std::vector<fs::path>& roots, std::string_view requested,
                                          std::string& error) {
  if (roots.empty()) {
    error = "no workspace is configured";
    return std::nullopt;
  }
  if (requested.empty() || requested.find('\0') != std::string_view::npos) {
    error = "invalid path";
    return std::nullopt;
  }
  // UTF-8 in, so non-ASCII names work on Windows too.
  const fs::path asked(std::u8string_view(reinterpret_cast<const char8_t*>(requested.data()), requested.size()));
  if (std::any_of(asked.begin(), asked.end(), [](const fs::path& part) { return part == ".."; })) {
    error = "'..' is not allowed in paths";
    return std::nullopt;
  }
  const fs::path lexical = (asked.is_absolute() ? asked : roots.front() / asked).lexically_normal();

  std::error_code ec;
  if (fs::is_symlink(fs::symlink_status(lexical, ec)) && !fs::exists(lexical, ec)) {
    error = "dangling symlink";
    return std::nullopt;
  }
  fs::path resolved = fs::weakly_canonical(lexical, ec);
  if (ec) {
    error = "cannot resolve path: " + ec.message();
    return std::nullopt;
  }
  for (const auto& root : roots) {
    fs::path canonicalRoot = fs::weakly_canonical(root, ec);
    if (!ec && isUnderPath(resolved, canonicalRoot)) {
      const auto u8 = resolved.generic_u8string();
      return ResolvedPath{resolved, std::string(u8.begin(), u8.end())};
    }
  }
  error = "path is outside the workspace";
  return std::nullopt;
}

fs::path backupFile(const fs::path& file, const fs::path& backupDir) {
  fs::create_directories(backupDir);
  const auto stamp =
      std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch())
          .count();
  fs::path target;
  for (int n = 0;; ++n) {
    const std::string prefix = std::to_string(stamp) + (n != 0 ? "-" + std::to_string(n) : "") + "-";
    target = backupDir / fs::path(std::u8string(prefix.begin(), prefix.end()) + file.filename().u8string());
    if (!fs::exists(target)) {
      break;
    }
  }
  if (fs::is_directory(file)) {
    fs::copy(file, target, fs::copy_options::recursive | fs::copy_options::copy_symlinks);
  } else {
    fs::copy_file(file, target);
  }
  return target;
}

}  // namespace od::core::tools
