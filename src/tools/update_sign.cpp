// od-update-sign: release helper for spec 14.5. Not shipped in packages.
//   od-update-sign keygen <private-key-file>      writes a new base64 seed, prints the public key
//   od-update-sign pubkey <private-key-file>      prints the public key (base64, for OD_UPDATE_PUBLIC_KEY)
//   od-update-sign sign <manifest.json> <private-key-file>   prints the signed update-manifest.json
//   od-update-sign verify <update-manifest.json> <public-key-base64>
// The private key file may be "-" to read OD_UPDATE_PRIVATE_KEY from the environment (CI secret).
#include <cstdio>
#include <exception>
#include <stdexcept>
#include <string>
#include <string_view>

#include <QFile>
#include <QString>
#include <QtGlobal>

#include "od/infra/updater/Updater.hpp"

namespace {

QByteArray readFile(const char* path) {
  QFile f(QString::fromLocal8Bit(path));
  if (!f.open(QIODevice::ReadOnly)) {
    throw std::runtime_error(std::string("cannot read ") + path);
  }
  return f.readAll();
}

QByteArray privateKey(const char* path) {
  const QByteArray text = std::string_view(path) == "-" ? qgetenv("OD_UPDATE_PRIVATE_KEY") : readFile(path);
  const auto key = QByteArray::fromBase64Encoding(text.trimmed(), QByteArray::AbortOnBase64DecodingErrors);
  if (!key || key.decoded.size() != 32) {
    throw std::runtime_error("the private key must be 32 bytes in base64");
  }
  return key.decoded;
}

int usage() {
  std::fputs("usage: od-update-sign keygen|pubkey|sign|verify ...\n", stderr);
  return 2;
}

}  // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    return usage();
  }
  const std::string_view cmd = argv[1];
  try {
    if (cmd == "keygen") {
      const auto kp = od::infra::updater::generateKeyPair();
      QFile f(QString::fromLocal8Bit(argv[2]));
      if (!f.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        throw std::runtime_error("refusing to overwrite or cannot create the key file");
      }
      f.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
      f.write(kp.privateKey.toBase64() + '\n');
      std::printf("%s\n", kp.publicKey.toBase64().constData());
      return 0;
    }
    if (cmd == "pubkey") {
      std::printf("%s\n", od::infra::updater::publicKeyFor(privateKey(argv[2])).toBase64().constData());
      return 0;
    }
    if (cmd == "sign" && argc == 4) {
      const QByteArray manifest = readFile(argv[2]);
      const QByteArray priv = privateKey(argv[3]);
      (void)od::core::update::parseManifest(
          std::string_view(manifest.constData(), static_cast<std::size_t>(manifest.size())));
      std::fputs(od::infra::updater::makeEnvelope(manifest, priv).constData(), stdout);
      return 0;
    }
    if (cmd == "verify" && argc == 4) {
      const auto pub = QByteArray::fromBase64(QByteArray(argv[3]));
      const auto m = od::infra::updater::openEnvelope(readFile(argv[2]), pub);
      std::printf("OK %s (%s)\n", m.version.toString().c_str(),
                  std::string(od::core::update::toString(m.channel)).c_str());
      return 0;
    }
    return usage();
  } catch (const std::exception& e) {
    std::fprintf(stderr, "od-update-sign: %s\n", e.what());
    return 1;
  }
}
