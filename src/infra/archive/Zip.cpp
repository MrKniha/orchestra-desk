#include "od/infra/archive/Zip.hpp"

#include <algorithm>
#include <deque>
#include <fstream>
#include <stdexcept>

#include <zip.h>

namespace od::infra::archive {
namespace {

namespace fs = std::filesystem;

fs::path u8(const std::string& s) {
  return fs::path(std::u8string(s.begin(), s.end()));
}

}  // namespace

std::optional<fs::path> safeEntry(std::string name) {
  std::replace(name.begin(), name.end(), '\\', '/');
  if (name.empty() || name[0] == '/' || name.find(':') != std::string::npos) {
    return std::nullopt;
  }
  fs::path rel;
  std::size_t start = 0;
  while (start <= name.size()) {
    const auto slash = name.find('/', start);
    const auto part = name.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
    if (part == "..") {
      return std::nullopt;
    }
    if (!part.empty() && part != ".") {
      rel /= u8(part);
    }
    if (slash == std::string::npos) {
      break;
    }
    start = slash + 1;
  }
  if (rel.empty()) {
    return std::nullopt;
  }
  return rel;
}

std::vector<std::string> unpackZip(const fs::path& zipPath, const fs::path& dir, const UnzipLimits& limits) {
  std::error_code ec;
  const auto size = fs::file_size(zipPath, ec);
  if (ec || size > limits.maxZipBytes) {
    throw std::runtime_error(ec ? "cannot read " + zipPath.string() : "the ZIP file is too large");
  }
  int err = 0;
  zip_t* z = zip_open(zipPath.string().c_str(), ZIP_RDONLY, &err);
  if (z == nullptr) {
    throw std::runtime_error("not a valid ZIP file: " + zipPath.string());
  }
  const auto fail = [&](const std::string& why) {
    zip_close(z);
    throw std::runtime_error(why);
  };
  const auto n = zip_get_num_entries(z, 0);
  if (n < 0 || static_cast<std::uint64_t>(n) > limits.maxEntries) {
    fail("the ZIP file has too many entries");
  }
  std::vector<std::string> files;
  std::uint64_t total = 0;
  for (zip_int64_t i = 0; i < n; ++i) {
    zip_stat_t st;
    if (zip_stat_index(z, static_cast<zip_uint64_t>(i), 0, &st) != 0) {
      fail("cannot read ZIP entry " + std::to_string(i));
    }
    const std::string name = st.name;
    const auto rel = safeEntry(name);
    if (!rel) {
      fail("unsafe path in the ZIP file: " + name);
    }
    zip_uint8_t os = 0;
    zip_uint32_t attrs = 0;
    if (zip_file_get_external_attributes(z, static_cast<zip_uint64_t>(i), 0, &os, &attrs) == 0 &&
        os == ZIP_OPSYS_UNIX && ((attrs >> 16) & 0170000) == 0120000) {
      fail("symbolic link in the ZIP file: " + name);
    }
    if (!name.empty() && (name.back() == '/' || name.back() == '\\')) {
      fs::create_directories(dir / *rel);
      continue;
    }
    total += st.size;
    if (total > limits.maxUnpackedBytes) {
      fail("the ZIP file unpacks to more than " + std::to_string(limits.maxUnpackedBytes / (1024 * 1024)) + " MiB");
    }
    fs::create_directories((dir / *rel).parent_path());
    zip_file_t* f = zip_fopen_index(z, static_cast<zip_uint64_t>(i), 0);
    if (f == nullptr) {
      fail("cannot open ZIP entry " + name);
    }
    std::ofstream out(dir / *rel, std::ios::binary);
    char buf[64 * 1024];
    std::uint64_t written = 0;
    for (;;) {
      const auto got = zip_fread(f, buf, sizeof buf);
      if (got < 0) {
        zip_fclose(f);
        fail("corrupt ZIP entry " + name);
      }
      if (got == 0) {
        break;
      }
      written += static_cast<std::uint64_t>(got);
      if (written > st.size) {  // the header lied (zip bomb)
        zip_fclose(f);
        fail("ZIP entry larger than declared: " + name);
      }
      out.write(buf, static_cast<std::streamsize>(got));
    }
    zip_fclose(f);
#if !defined(_WIN32)
    if (os == ZIP_OPSYS_UNIX && ((attrs >> 16) & 0100) != 0) {
      fs::permissions(dir / *rel, fs::perms::owner_exec, fs::perm_options::add, ec);
    }
#endif
    files.push_back(rel->generic_string());
  }
  zip_close(z);
  return files;
}

struct ZipWriter::Impl {
  zip_t* zip = nullptr;
  std::deque<std::string> buffers;  // addBytes data must live (and not move) until zip_close
};

ZipWriter::ZipWriter(const fs::path& file) : impl_(new Impl) {
  int err = 0;
  impl_->zip = zip_open(file.string().c_str(), ZIP_CREATE | ZIP_TRUNCATE, &err);
  if (impl_->zip == nullptr) {
    delete impl_;
    impl_ = nullptr;
    throw std::runtime_error("cannot create " + file.string());
  }
}

ZipWriter::~ZipWriter() {
  if (impl_ != nullptr) {
    if (impl_->zip != nullptr) {
      zip_discard(impl_->zip);
    }
    delete impl_;
  }
}

void ZipWriter::addFile(const std::string& entryName, const fs::path& source) {
  zip_source_t* src = zip_source_file(impl_->zip, source.string().c_str(), 0,
                                      -1);  // -1: to the end (ZIP_LENGTH_TO_END in newer libzip)
  if (src == nullptr || zip_file_add(impl_->zip, entryName.c_str(), src, ZIP_FL_ENC_UTF_8 | ZIP_FL_OVERWRITE) < 0) {
    if (src != nullptr) {
      zip_source_free(src);
    }
    throw std::runtime_error("cannot add " + entryName + " to the ZIP file");
  }
}

void ZipWriter::addBytes(const std::string& entryName, const std::string& bytes) {
  impl_->buffers.push_back(bytes);
  const auto& data = impl_->buffers.back();
  zip_source_t* src = zip_source_buffer(impl_->zip, data.data(), data.size(), 0);
  if (src == nullptr || zip_file_add(impl_->zip, entryName.c_str(), src, ZIP_FL_ENC_UTF_8 | ZIP_FL_OVERWRITE) < 0) {
    if (src != nullptr) {
      zip_source_free(src);
    }
    throw std::runtime_error("cannot add " + entryName + " to the ZIP file");
  }
}

void ZipWriter::close() {
  if (zip_close(impl_->zip) != 0) {
    const std::string why = zip_strerror(impl_->zip);
    zip_discard(impl_->zip);
    impl_->zip = nullptr;
    throw std::runtime_error("cannot write the ZIP file: " + why);
  }
  impl_->zip = nullptr;
}

}  // namespace od::infra::archive
