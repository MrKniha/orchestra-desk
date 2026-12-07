#pragma once

#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>

namespace od::core::config {

// Secrets (API keys, bearer tokens) live only in the OS keychain (spec 6.3, 11.7).
// The interface is asynchronous because OS keychains may block or prompt the user.
// Callbacks run on the thread that owns the store (the GUI thread for KeychainSecretStore).
class ISecretStore {
 public:
  using ReadCallback = std::function<void(std::optional<std::string> value, std::string error)>;
  using DoneCallback = std::function<void(std::string error)>;  // empty error = success

  virtual ~ISecretStore() = default;
  virtual void read(const std::string& key, ReadCallback done) = 0;
  virtual void write(const std::string& key, const std::string& value, DoneCallback done) = 0;
  virtual void remove(const std::string& key, DoneCallback done) = 0;
};

// For tests and --profile sandboxes. Calls back synchronously.
class InMemorySecretStore final : public ISecretStore {
 public:
  void read(const std::string& key, ReadCallback done) override {
    std::optional<std::string> value;
    {
      const std::lock_guard lock(mutex_);
      if (auto it = values_.find(key); it != values_.end()) {
        value = it->second;
      }
    }
    done(std::move(value), {});
  }
  void write(const std::string& key, const std::string& value, DoneCallback done) override {
    {
      const std::lock_guard lock(mutex_);
      values_[key] = value;
    }
    done({});
  }
  void remove(const std::string& key, DoneCallback done) override {
    {
      const std::lock_guard lock(mutex_);
      values_.erase(key);
    }
    done({});
  }

 private:
  std::mutex mutex_;
  std::map<std::string, std::string> values_;
};

// Stable key naming, e.g. secretKey("provider", "anthropic", "api_key") == "provider/anthropic/api_key".
[[nodiscard]] inline std::string secretKey(const std::string& kind, const std::string& id, const std::string& field) {
  return kind + "/" + id + "/" + field;
}

}  // namespace od::core::config
