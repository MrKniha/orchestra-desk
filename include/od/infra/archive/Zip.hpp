#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace od::infra::archive {

struct UnzipLimits {
  std::uint64_t maxZipBytes = 100U * 1024U * 1024U;
  std::uint64_t maxUnpackedBytes = 100U * 1024U * 1024U;
  std::size_t maxEntries = 2000;
};

// A zip entry name that stays inside the target folder (zip-slip), as a relative path, or nothing.
[[nodiscard]] std::optional<std::filesystem::path> safeEntry(std::string name);

// Unpacks into `dir` (which must exist). Refuses unsafe paths, symbolic links, too many entries, archives that unpack
// beyond the limit and entries larger than their header says (zip bombs). Throws std::runtime_error; the caller
// removes `dir` on failure. Returns the unpacked files as '/'-separated relative paths.
std::vector<std::string> unpackZip(const std::filesystem::path& zip, const std::filesystem::path& dir,
                                   const UnzipLimits& limits);

// Writes a new ZIP file. Entries are added from disk; the file is written by close() (or the destructor, which
// discards it on failure).
class ZipWriter {
 public:
  explicit ZipWriter(const std::filesystem::path& file);
  ~ZipWriter();
  ZipWriter(const ZipWriter&) = delete;
  ZipWriter& operator=(const ZipWriter&) = delete;
  ZipWriter(ZipWriter&&) = delete;
  ZipWriter& operator=(ZipWriter&&) = delete;

  void addFile(const std::string& entryName, const std::filesystem::path& source);
  void addBytes(const std::string& entryName, const std::string& bytes);
  void close();

 private:
  struct Impl;
  Impl* impl_ = nullptr;
};

}  // namespace od::infra::archive
