#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "od/infra/db/Database.hpp"

namespace od::infra::db {

// Where a version came from (spec 9.2): kind is agent, task, conversation, input (an artifact or file it was made
// from) or tool; ref is the id or path.
struct Provenance {
  std::string kind;
  std::string ref;
  std::string detailJson = "{}";
};

struct ArtifactInfo {
  std::string id;
  std::string name;
  int currentVersion = 0;
  std::int64_t createdUs = 0;
  std::int64_t updatedUs = 0;
};

struct ArtifactVersion {
  std::string artifactId;
  int version = 0;
  std::string fileName;
  std::int64_t size = 0;
  std::string sha256;
  std::string author;  // "user", "assistant", "agent:<id>"
  std::optional<std::string> taskId;
  std::optional<int> parentVersion;
  std::string note;
  std::int64_t createdUs = 0;
  std::vector<Provenance> provenance;
};

struct NewArtifactVersion {
  std::string id;    // used when the artifact is new
  std::string name;  // unique within the project; an existing name gets a new version
  std::string fileName;
  std::string content;
  std::string author;
  std::optional<std::string> taskId;
  std::string note;
  std::int64_t nowUs = 0;
  std::vector<Provenance> provenance;
};

// Versioned artifacts of one project (spec 9.2). Files live in <artifactsDir>/<id>/v<N>/<fileName>; rows in
// project.db. Every save makes a new immutable version. Run on the project's writer thread (saves) or a reader.
class ArtifactRepository {
 public:
  static ArtifactVersion save(Database& db, const std::filesystem::path& artifactsDir, NewArtifactVersion v);
  // Copies an older version's content into a new version whose parent is the current one.
  static ArtifactVersion restore(Database& db, const std::filesystem::path& artifactsDir, const std::string& id,
                                 int version, const std::string& author, std::int64_t nowUs);

  [[nodiscard]] static std::vector<ArtifactInfo> list(Database& db);  // newest change first
  [[nodiscard]] static std::optional<ArtifactInfo> find(Database& db, const std::string& idOrName);
  [[nodiscard]] static std::vector<ArtifactVersion> versions(Database& db, const std::string& id);  // newest first
  // The content, checked against the stored SHA-256; throws std::runtime_error if the file was changed or removed.
  [[nodiscard]] static std::string read(Database& db, const std::filesystem::path& artifactsDir, const std::string& id,
                                        int version);
  [[nodiscard]] static std::vector<std::string> search(Database& db, const std::string& query, int limit = 50);
};

}  // namespace od::infra::db
