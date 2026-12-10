#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

#include <QByteArray>
#include <QUrl>

#include "od/core/update/Update.hpp"
#include "od/infra/net/HttpClient.hpp"

namespace od::infra::updater {

// Ed25519 with OpenSSL 3 (ADR-0016). Keys are the raw 32-byte forms, signatures 64 bytes.
[[nodiscard]] bool verifyEd25519(const QByteArray& publicKey, const QByteArray& message, const QByteArray& signature);

struct KeyPair {
  QByteArray privateKey;  // 32-byte seed
  QByteArray publicKey;   // 32 bytes
};
[[nodiscard]] KeyPair generateKeyPair();
[[nodiscard]] QByteArray publicKeyFor(const QByteArray& privateKey);
[[nodiscard]] QByteArray signEd25519(const QByteArray& privateKey, const QByteArray& message);

// update-manifest.json is an envelope: {"payload": base64(manifest JSON), "signature": base64(Ed25519(payload))}.
// Signing the exact payload bytes avoids any JSON canonicalisation question.
[[nodiscard]] QByteArray makeEnvelope(const QByteArray& manifestJson, const QByteArray& privateKey);

// Verifies the signature first, then parses. Throws std::runtime_error with the reason.
[[nodiscard]] core::update::Manifest openEnvelope(const QByteArray& envelope, const QByteArray& publicKey);

inline constexpr qint64 kMaxManifestBytes = 256 * 1024;
inline constexpr std::uint64_t kMaxPackageBytes = 2ULL * 1024 * 1024 * 1024;

// The key of this build's package in Manifest::packages ("" = no self-update on this platform).
// `appImagePath` is $APPIMAGE when running from an AppImage.
[[nodiscard]] std::string platformKey(const QByteArray& appImagePath);

// Both run their callbacks on the HTTP client's thread, exactly once.
using ManifestCallback = std::function<void(std::optional<core::update::Manifest>, std::string error)>;
void fetchManifest(net::IHttpClient& http, const QUrl& url, const QByteArray& publicKey, ManifestCallback done);

struct DownloadCallbacks {
  std::function<void(std::uint64_t received, std::uint64_t total)> progress;
  std::function<void(std::string error)> finished;  // empty error = `dest` holds the verified package
};
// Streams to `dest`.part, checks size and SHA-256, then renames to `dest`. A mismatch deletes the file.
void downloadPackage(net::IHttpClient& http, const core::update::Package& package, std::filesystem::path dest,
                     DownloadCallbacks callbacks);

// AppImage self-update: the new file replaces `target` with one rename in the same folder.
void replaceFileAtomically(const std::filesystem::path& newFile, const std::filesystem::path& target);

}  // namespace od::infra::updater
