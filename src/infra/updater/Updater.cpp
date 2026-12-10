#include "od/infra/updater/Updater.hpp"

#include <fstream>
#include <memory>
#include <stdexcept>
#include <system_error>

#include <openssl/evp.h>

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>

namespace od::infra::updater {

namespace {

struct PKeyFree {
  void operator()(EVP_PKEY* k) const { EVP_PKEY_free(k); }
};
struct CtxFree {
  void operator()(EVP_MD_CTX* c) const { EVP_MD_CTX_free(c); }
};
using PKey = std::unique_ptr<EVP_PKEY, PKeyFree>;
using MdCtx = std::unique_ptr<EVP_MD_CTX, CtxFree>;

const unsigned char* bytes(const QByteArray& b) {
  return reinterpret_cast<const unsigned char*>(b.constData());
}

std::size_t size(const QByteArray& b) {
  return static_cast<std::size_t>(b.size());
}

QByteArray strictBase64(const QJsonValue& v) {
  if (!v.isString()) {
    return {};
  }
  auto r = QByteArray::fromBase64Encoding(v.toString().toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
  return r ? *r : QByteArray();
}

}  // namespace

bool verifyEd25519(const QByteArray& publicKey, const QByteArray& message, const QByteArray& signature) {
  if (publicKey.size() != 32 || signature.size() != 64) {
    return false;
  }
  const PKey key(EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, bytes(publicKey), size(publicKey)));
  const MdCtx ctx(EVP_MD_CTX_new());
  if (!key || !ctx || EVP_DigestVerifyInit(ctx.get(), nullptr, nullptr, nullptr, key.get()) != 1) {
    return false;
  }
  return EVP_DigestVerify(ctx.get(), bytes(signature), size(signature), bytes(message), size(message)) == 1;
}

KeyPair generateKeyPair() {
  EVP_PKEY* raw = nullptr;
  std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)> ctx(EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, nullptr),
                                                                  &EVP_PKEY_CTX_free);
  if (!ctx || EVP_PKEY_keygen_init(ctx.get()) != 1 || EVP_PKEY_keygen(ctx.get(), &raw) != 1) {
    throw std::runtime_error("Ed25519 key generation failed");
  }
  const PKey key(raw);
  KeyPair kp;
  kp.privateKey.resize(32);
  kp.publicKey.resize(32);
  std::size_t privLen = 32;
  std::size_t pubLen = 32;
  if (EVP_PKEY_get_raw_private_key(key.get(), reinterpret_cast<unsigned char*>(kp.privateKey.data()), &privLen) != 1 ||
      EVP_PKEY_get_raw_public_key(key.get(), reinterpret_cast<unsigned char*>(kp.publicKey.data()), &pubLen) != 1) {
    throw std::runtime_error("Ed25519 key export failed");
  }
  return kp;
}

QByteArray publicKeyFor(const QByteArray& privateKey) {
  const PKey key(privateKey.size() == 32
                     ? EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr, bytes(privateKey), size(privateKey))
                     : nullptr);
  QByteArray pub(32, '\0');
  std::size_t len = 32;
  if (!key || EVP_PKEY_get_raw_public_key(key.get(), reinterpret_cast<unsigned char*>(pub.data()), &len) != 1) {
    throw std::runtime_error("invalid Ed25519 private key");
  }
  return pub;
}

QByteArray signEd25519(const QByteArray& privateKey, const QByteArray& message) {
  if (privateKey.size() != 32) {
    throw std::runtime_error("Ed25519 private key must be 32 bytes");
  }
  const PKey key(EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr, bytes(privateKey), size(privateKey)));
  const MdCtx ctx(EVP_MD_CTX_new());
  QByteArray sig(64, '\0');
  std::size_t sigLen = 64;
  if (!key || !ctx || EVP_DigestSignInit(ctx.get(), nullptr, nullptr, nullptr, key.get()) != 1 ||
      EVP_DigestSign(ctx.get(), reinterpret_cast<unsigned char*>(sig.data()), &sigLen, bytes(message), size(message)) !=
          1) {
    throw std::runtime_error("Ed25519 signing failed");
  }
  return sig;
}

QByteArray makeEnvelope(const QByteArray& manifestJson, const QByteArray& privateKey) {
  QJsonObject o;
  o[QStringLiteral("payload")] = QString::fromLatin1(manifestJson.toBase64());
  o[QStringLiteral("signature")] = QString::fromLatin1(signEd25519(privateKey, manifestJson).toBase64());
  return QJsonDocument(o).toJson(QJsonDocument::Indented);
}

core::update::Manifest openEnvelope(const QByteArray& envelope, const QByteArray& publicKey) {
  if (envelope.size() > kMaxManifestBytes) {
    throw std::runtime_error("update manifest is too large");
  }
  const QJsonDocument doc = QJsonDocument::fromJson(envelope);
  if (!doc.isObject()) {
    throw std::runtime_error("update manifest is not a signed envelope");
  }
  const QByteArray payload = strictBase64(doc.object().value(QStringLiteral("payload")));
  const QByteArray signature = strictBase64(doc.object().value(QStringLiteral("signature")));
  if (payload.isEmpty() || signature.isEmpty()) {
    throw std::runtime_error("update manifest is not a signed envelope");
  }
  if (!verifyEd25519(publicKey, payload, signature)) {
    throw std::runtime_error("update manifest signature is invalid");
  }
  return core::update::parseManifest(std::string_view(payload.constData(), size(payload)));
}

std::string platformKey(const QByteArray& appImagePath) {
#if defined(Q_OS_WIN)
  (void)appImagePath;
  return std::string(core::update::kWindowsX64);
#elif defined(Q_OS_MACOS)
  (void)appImagePath;
#if defined(Q_PROCESSOR_ARM)
  return std::string(core::update::kMacArm64);
#else
  return std::string(core::update::kMacX64);
#endif
#else
  return std::string(appImagePath.isEmpty() ? core::update::kLinuxDeb : core::update::kLinuxAppImage);
#endif
}

void fetchManifest(net::IHttpClient& http, const QUrl& url, const QByteArray& publicKey, ManifestCallback done) {
  if (!net::isAllowedEndpoint(url)) {
    http.schedule(std::chrono::milliseconds(0), [done] { done(std::nullopt, "the update URL must use https"); });
    return;
  }
  http.schedule(std::chrono::milliseconds(0), [&http, url, publicKey, done = std::move(done)] {
    struct State {
      int status = 0;
      QByteArray body;
      bool tooLarge = false;
    };
    auto st = std::make_shared<State>();
    net::HttpRequest req;
    req.method = "GET";
    req.url = url;
    req.transferTimeout = std::chrono::seconds(30);
    net::HttpCallbacks cb;
    cb.onResponse = [st](int status, const auto&) { st->status = status; };
    cb.onData = [st](const QByteArray& chunk) {
      if (st->body.size() + chunk.size() > kMaxManifestBytes) {
        st->tooLarge = true;
      } else {
        st->body += chunk;
      }
    };
    cb.onFinished = [st, publicKey, done](const net::HttpError& e) {
      if (e.kind != net::HttpError::Kind::None) {
        done(std::nullopt, e.message);
        return;
      }
      if (st->status != 200) {
        done(std::nullopt, "update server answered HTTP " + std::to_string(st->status));
        return;
      }
      if (st->tooLarge) {
        done(std::nullopt, "update manifest is too large");
        return;
      }
      try {
        done(openEnvelope(st->body, publicKey), {});
      } catch (const std::exception& ex) {
        done(std::nullopt, ex.what());
      }
    };
    (void)http.start(std::move(req), std::move(cb));
  });
}

void downloadPackage(net::IHttpClient& http, const core::update::Package& package, std::filesystem::path dest,
                     DownloadCallbacks callbacks) {
  http.schedule(std::chrono::milliseconds(0), [&http, package, dest = std::move(dest), callbacks] {
    struct State {
      std::ofstream out;
      QCryptographicHash hash{QCryptographicHash::Sha256};
      std::uint64_t received = 0;
      int status = 0;
      std::string error;
    };
    auto st = std::make_shared<State>();
    const auto part = std::filesystem::path(dest).concat(".part");
    std::error_code ec;
    std::filesystem::create_directories(dest.parent_path(), ec);
    st->out.open(part, std::ios::binary | std::ios::trunc);
    if (!st->out) {
      callbacks.finished("cannot write " + part.string());
      return;
    }
    const std::uint64_t limit = package.size > 0 ? package.size : kMaxPackageBytes;
    net::HttpRequest req;
    req.method = "GET";
    req.url = QUrl(QString::fromStdString(package.url));
    req.transferTimeout = std::chrono::seconds(60);
    net::HttpCallbacks cb;
    cb.onResponse = [st](int status, const auto&) { st->status = status; };
    cb.onData = [st, limit, total = package.size, progress = callbacks.progress](const QByteArray& chunk) {
      if (!st->error.empty() || st->status != 200) {
        return;
      }
      st->received += static_cast<std::uint64_t>(chunk.size());
      if (st->received > limit) {
        st->error = "update package is larger than announced";
        return;
      }
      st->hash.addData(chunk);
      st->out.write(chunk.constData(), chunk.size());
      if (progress) {
        progress(st->received, total);
      }
    };
    cb.onFinished = [st, package, dest, part, done = callbacks.finished](const net::HttpError& e) {
      st->out.close();
      std::string error = st->error;
      if (error.empty() && e.kind != net::HttpError::Kind::None) {
        error = e.message;
      }
      if (error.empty() && st->status != 200) {
        error = "update server answered HTTP " + std::to_string(st->status);
      }
      if (error.empty() && package.size > 0 && st->received != package.size) {
        error = "update package size does not match the manifest";
      }
      if (error.empty() && st->hash.result().toHex().toStdString() != package.sha256) {
        error = "update package SHA-256 does not match the manifest";
      }
      std::error_code fsError;
      if (error.empty()) {
        std::filesystem::rename(part, dest, fsError);
        if (fsError) {
          error = "cannot move the update into place: " + fsError.message();
        }
      }
      if (!error.empty()) {
        std::filesystem::remove(part, fsError);
      }
      done(error);
    };
    (void)http.start(std::move(req), std::move(cb));
  });
}

void replaceFileAtomically(const std::filesystem::path& newFile, const std::filesystem::path& target) {
  // Copy next to the target first: rename is only atomic within one file system.
  const auto staged = std::filesystem::path(target).concat(".new");
  std::filesystem::copy_file(newFile, staged, std::filesystem::copy_options::overwrite_existing);
  std::filesystem::permissions(staged,
                               std::filesystem::perms::owner_all | std::filesystem::perms::group_read |
                                   std::filesystem::perms::group_exec | std::filesystem::perms::others_read |
                                   std::filesystem::perms::others_exec,
                               std::filesystem::perm_options::replace);
  std::filesystem::rename(staged, target);
}

}  // namespace od::infra::updater
