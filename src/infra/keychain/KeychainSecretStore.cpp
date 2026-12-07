#include "od/infra/keychain/KeychainSecretStore.hpp"

#if __has_include(<qt6keychain/keychain.h>)
#include <qt6keychain/keychain.h>  // installed package
#else
#include <qtkeychain/keychain.h>  // FetchContent build tree (ADR-0005)
#endif

namespace od::infra::keychain {
namespace {

std::string errorText(const QKeychain::Job& job) {
  return job.error() == QKeychain::NoError ? std::string{} : job.errorString().toStdString();
}

}  // namespace

KeychainSecretStore::KeychainSecretStore(QString service) : service_(std::move(service)) {}

void KeychainSecretStore::read(const std::string& key, ReadCallback done) {
  auto* job = new QKeychain::ReadPasswordJob(service_);  // auto-deletes after finished
  job->setKey(QString::fromStdString(key));
  QObject::connect(job, &QKeychain::Job::finished, job, [job, done = std::move(done)](QKeychain::Job*) {
    if (job->error() == QKeychain::EntryNotFound) {
      done(std::nullopt, {});
    } else if (job->error() != QKeychain::NoError) {
      done(std::nullopt, errorText(*job));
    } else {
      done(job->textData().toStdString(), {});
    }
  });
  job->start();
}

void KeychainSecretStore::write(const std::string& key, const std::string& value, DoneCallback done) {
  auto* job = new QKeychain::WritePasswordJob(service_);
  job->setKey(QString::fromStdString(key));
  job->setTextData(QString::fromStdString(value));
  QObject::connect(job, &QKeychain::Job::finished, job,
                   [job, done = std::move(done)](QKeychain::Job*) { done(errorText(*job)); });
  job->start();
}

void KeychainSecretStore::remove(const std::string& key, DoneCallback done) {
  auto* job = new QKeychain::DeletePasswordJob(service_);
  job->setKey(QString::fromStdString(key));
  QObject::connect(job, &QKeychain::Job::finished, job, [job, done = std::move(done)](QKeychain::Job*) {
    done(job->error() == QKeychain::EntryNotFound ? std::string{} : errorText(*job));
  });
  job->start();
}

}  // namespace od::infra::keychain
