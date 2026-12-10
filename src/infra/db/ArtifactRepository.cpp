#include "od/infra/db/ArtifactRepository.hpp"

#include <algorithm>
#include <stdexcept>

#include <QCryptographicHash>
#include <QString>

#include "od/core/chat/Chat.hpp"
#include "od/core/projects/Project.hpp"
#include "od/core/util/AtomicFile.hpp"

namespace od::infra::db {
namespace {

namespace fs = std::filesystem;

constexpr std::size_t kMaxIndexedBytes = 1024U * 1024U;

std::string sha256(const std::string& bytes) {
  return QCryptographicHash::hash(QByteArrayView(bytes.data(), static_cast<qsizetype>(bytes.size())),
                                  QCryptographicHash::Sha256)
      .toHex()
      .toStdString();
}

fs::path u8(const std::string& s) {
  return fs::path(std::u8string(s.begin(), s.end()));
}

fs::path versionFile(const fs::path& artifactsDir, const std::string& id, int version, const std::string& fileName) {
  return artifactsDir / u8(id) / ("v" + std::to_string(version)) / u8(fileName);
}

bool isText(const std::string& bytes) {
  return bytes.size() <= kMaxIndexedBytes && bytes.find('\0') == std::string::npos &&
         QString::fromUtf8(bytes.data(), static_cast<qsizetype>(bytes.size())).toUtf8().size() ==
             static_cast<qsizetype>(bytes.size());
}

ArtifactVersion readVersionRow(Statement& st) {
  ArtifactVersion v;
  v.artifactId = st.text(0);
  v.version = static_cast<int>(st.int64(1));
  v.fileName = st.text(2);
  v.size = st.int64(3);
  v.sha256 = st.text(4);
  v.author = st.text(5);
  v.taskId = st.optText(6);
  if (const auto p = st.optInt64(7)) {
    v.parentVersion = static_cast<int>(*p);
  }
  v.note = st.text(8);
  v.createdUs = st.int64(9);
  return v;
}

constexpr const char* kVersionColumns =
    "artifact_id, version, file_name, size, sha256, author, task_id, parent_version, note, created_us";

}  // namespace

ArtifactVersion ArtifactRepository::save(Database& db, const fs::path& artifactsDir, NewArtifactVersion n) {
  if (n.name.empty() || n.name.size() > 200) {
    throw std::runtime_error("an artifact needs a name of at most 200 characters");
  }
  if (n.fileName.empty()) {
    n.fileName = n.name;
  }
  if (!core::projects::isSafeRelativePath(n.fileName) || n.fileName.find('/') != std::string::npos) {
    throw std::runtime_error("invalid artifact file name: " + n.fileName);
  }
  // No transaction here: writer-queue jobs already run in their own SAVEPOINT.
  ArtifactInfo info;
  if (auto existing = find(db, n.name)) {
    info = *existing;
  } else {
    if (n.id.empty() || !core::projects::isSafeRelativePath(n.id) || n.id.find('/') != std::string::npos) {
      throw std::runtime_error("invalid artifact id");
    }
    info.id = n.id;
    info.name = n.name;
    db.prepare("INSERT INTO artifacts(id, name, current_version, created_us, updated_us) VALUES(?1, ?2, 0, ?3, ?3)")
        .bind(1, info.id)
        .bind(2, info.name)
        .bind(3, n.nowUs)
        .run();
  }
  ArtifactVersion v;
  v.artifactId = info.id;
  v.version = info.currentVersion + 1;
  v.fileName = n.fileName;
  v.size = static_cast<std::int64_t>(n.content.size());
  v.sha256 = sha256(n.content);
  v.author = n.author;
  v.taskId = n.taskId;
  if (info.currentVersion > 0) {
    v.parentVersion = info.currentVersion;
  }
  v.note = n.note;
  v.createdUs = n.nowUs;
  v.provenance = std::move(n.provenance);

  // The file first: a crash before the commit leaves an orphan folder, never a row without content.
  const auto file = versionFile(artifactsDir, v.artifactId, v.version, v.fileName);
  fs::create_directories(file.parent_path());
  core::util::writeFileAtomic(file, n.content);

  db.prepare(std::string("INSERT INTO artifact_versions(") + kVersionColumns +
             ") VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10)")
      .bind(1, v.artifactId)
      .bind(2, std::int64_t{v.version})
      .bind(3, v.fileName)
      .bind(4, v.size)
      .bind(5, v.sha256)
      .bind(6, v.author)
      .bind(7, v.taskId)
      .bind(8, v.parentVersion ? std::optional<std::int64_t>(*v.parentVersion) : std::nullopt)
      .bind(9, v.note)
      .bind(10, v.createdUs)
      .run();
  auto prov = db.prepare(
      "INSERT INTO artifact_provenance(artifact_id, version, kind, ref, detail_json) VALUES(?1, ?2, ?3, ?4, ?5)");
  for (const auto& p : v.provenance) {
    prov.bind(1, v.artifactId).bind(2, std::int64_t{v.version}).bind(3, p.kind).bind(4, p.ref).bind(5, p.detailJson);
    prov.run();
    prov.reset();
  }
  db.prepare("UPDATE artifacts SET current_version = ?2, updated_us = ?3 WHERE id = ?1")
      .bind(1, v.artifactId)
      .bind(2, std::int64_t{v.version})
      .bind(3, n.nowUs)
      .run();
  db.prepare("DELETE FROM artifacts_fts WHERE artifact_id = ?1").bind(1, v.artifactId).run();
  db.prepare("INSERT INTO artifacts_fts(artifact_id, name, content) VALUES(?1, ?2, ?3)")
      .bind(1, v.artifactId)
      .bind(2, info.name)
      .bind(3, isText(n.content) ? n.content : std::string())
      .run();
  return v;
}

ArtifactVersion ArtifactRepository::restore(Database& db, const fs::path& artifactsDir, const std::string& id,
                                            int version, const std::string& author, std::int64_t nowUs) {
  const auto info = find(db, id);
  if (!info) {
    throw std::runtime_error("no such artifact: " + id);
  }
  const auto all = versions(db, id);
  const auto it = std::find_if(all.begin(), all.end(), [&](const ArtifactVersion& v) { return v.version == version; });
  if (it == all.end()) {
    throw std::runtime_error("no such version: v" + std::to_string(version));
  }
  NewArtifactVersion n;
  n.name = info->name;
  n.fileName = it->fileName;
  n.content = read(db, artifactsDir, id, version);
  n.author = author;
  n.note = "restored from v" + std::to_string(version);
  n.nowUs = nowUs;
  n.provenance.push_back({"restore", id + "@v" + std::to_string(version), "{}"});
  return save(db, artifactsDir, std::move(n));
}

std::vector<ArtifactInfo> ArtifactRepository::list(Database& db) {
  std::vector<ArtifactInfo> out;
  auto st = db.prepare(
      "SELECT id, name, current_version, created_us, updated_us FROM artifacts ORDER BY updated_us DESC, name");
  while (st.step()) {
    out.push_back({st.text(0), st.text(1), static_cast<int>(st.int64(2)), st.int64(3), st.int64(4)});
  }
  return out;
}

std::optional<ArtifactInfo> ArtifactRepository::find(Database& db, const std::string& idOrName) {
  auto st = db.prepare(
      "SELECT id, name, current_version, created_us, updated_us FROM artifacts WHERE id = ?1 OR name = ?1"
      " ORDER BY id = ?1 DESC LIMIT 1");
  st.bind(1, idOrName);
  if (!st.step()) {
    return std::nullopt;
  }
  return ArtifactInfo{st.text(0), st.text(1), static_cast<int>(st.int64(2)), st.int64(3), st.int64(4)};
}

std::vector<ArtifactVersion> ArtifactRepository::versions(Database& db, const std::string& id) {
  std::vector<ArtifactVersion> out;
  auto st = db.prepare(std::string("SELECT ") + kVersionColumns +
                       " FROM artifact_versions WHERE artifact_id = ?1 ORDER BY version DESC");
  st.bind(1, id);
  while (st.step()) {
    out.push_back(readVersionRow(st));
  }
  auto prov =
      db.prepare("SELECT kind, ref, detail_json FROM artifact_provenance WHERE artifact_id = ?1 AND version = ?2");
  for (auto& v : out) {
    prov.bind(1, id).bind(2, std::int64_t{v.version});
    while (prov.step()) {
      v.provenance.push_back({prov.text(0), prov.text(1), prov.text(2)});
    }
    prov.reset();
  }
  return out;
}

std::string ArtifactRepository::read(Database& db, const fs::path& artifactsDir, const std::string& id, int version) {
  auto st = db.prepare("SELECT file_name, sha256 FROM artifact_versions WHERE artifact_id = ?1 AND version = ?2");
  st.bind(1, id).bind(2, std::int64_t{version});
  if (!st.step()) {
    throw std::runtime_error("no such artifact version: " + id + " v" + std::to_string(version));
  }
  const auto file = versionFile(artifactsDir, id, version, st.text(0));
  const auto content = core::util::readFile(file);
  if (!content) {
    throw std::runtime_error("the file of " + id + " v" + std::to_string(version) + " is missing");
  }
  if (sha256(*content) != st.text(1)) {
    throw std::runtime_error("the file of " + id + " v" + std::to_string(version) +
                             " was changed outside the app (hash mismatch)");
  }
  return *content;
}

std::vector<std::string> ArtifactRepository::search(Database& db, const std::string& query, int limit) {
  std::vector<std::string> out;
  const std::string q = core::chat::toFtsQuery(query);
  if (q.empty()) {
    return out;
  }
  auto st = db.prepare(
      "SELECT artifact_id FROM artifacts_fts WHERE artifacts_fts MATCH ?1 ORDER BY bm25(artifacts_fts)"
      " LIMIT ?2");
  st.bind(1, q).bind(2, std::int64_t{limit});
  while (st.step()) {
    out.push_back(st.text(0));
  }
  return out;
}

}  // namespace od::infra::db
