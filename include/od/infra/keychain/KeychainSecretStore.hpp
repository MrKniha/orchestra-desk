#pragma once

#include <QString>

#include "od/core/config/SecretStore.hpp"

namespace od::infra::keychain {

// ISecretStore over QtKeychain: Windows Credential Manager, macOS Keychain,
// Secret Service / KWallet on Linux. Jobs are asynchronous; callbacks run on the caller's thread.
class KeychainSecretStore final : public core::config::ISecretStore {
 public:
  explicit KeychainSecretStore(QString service = QStringLiteral("OrchestraDesk"));

  void read(const std::string& key, ReadCallback done) override;
  void write(const std::string& key, const std::string& value, DoneCallback done) override;
  void remove(const std::string& key, DoneCallback done) override;

 private:
  QString service_;
};

}  // namespace od::infra::keychain
