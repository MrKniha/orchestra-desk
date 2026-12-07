#include "od/core/util/AtomicFile.hpp"

#include <fstream>
#include <random>
#include <sstream>
#include <system_error>

namespace od::core::util {

void writeFileAtomic(const std::filesystem::path& path, std::string_view content) {
  namespace fs = std::filesystem;
  if (path.has_parent_path()) {
    fs::create_directories(path.parent_path());
  }
  std::random_device rd;
  auto tmp = path;
  tmp += ".tmp-" + std::to_string(rd());
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) {
      throw fs::filesystem_error("cannot open temp file", tmp, std::make_error_code(std::errc::io_error));
    }
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.flush();
    if (!out) {
      std::error_code ignored;
      fs::remove(tmp, ignored);
      throw fs::filesystem_error("cannot write temp file", tmp, std::make_error_code(std::errc::io_error));
    }
  }
  std::error_code ec;
  fs::rename(tmp, path, ec);  // replaces the target atomically (POSIX rename / MoveFileEx)
  if (ec) {
    std::error_code ignored;
    fs::remove(tmp, ignored);
    throw fs::filesystem_error("cannot replace file", tmp, path, ec);
  }
}

std::optional<std::string> readFile(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    if (!std::filesystem::exists(path)) {
      return std::nullopt;
    }
    throw std::filesystem::filesystem_error("cannot read file", path, std::make_error_code(std::errc::io_error));
  }
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

}  // namespace od::core::util
