#pragma once

#include <memory>
#include <mutex>
#include <string>
#include <utility>

#include <spdlog/details/log_msg.h>
#include <spdlog/details/null_mutex.h>
#include <spdlog/sinks/base_sink.h>

#include "od/infra/logging/Redactor.hpp"

namespace od::infra::logging {

// Decorator sink: redacts the message payload, then forwards it to the wrapped sink.
// Formatting is owned by the wrapped sink, so set_pattern/set_formatter are forwarded.
template <typename Mutex>
class RedactingSink final : public spdlog::sinks::base_sink<Mutex> {
 public:
  RedactingSink(std::shared_ptr<spdlog::sinks::sink> inner, std::shared_ptr<const Redactor> redactor)
      : inner_(std::move(inner)), redactor_(std::move(redactor)) {}

 protected:
  void sink_it_(const spdlog::details::log_msg& msg) override {
    const std::string clean = redactor_->redact(std::string_view(msg.payload.data(), msg.payload.size()));
    spdlog::details::log_msg copy = msg;
    copy.payload = spdlog::string_view_t(clean.data(), clean.size());
    inner_->log(copy);
  }

  void flush_() override { inner_->flush(); }

  void set_pattern_(const std::string& pattern) override { inner_->set_pattern(pattern); }

  void set_formatter_(std::unique_ptr<spdlog::formatter> formatter) override {
    inner_->set_formatter(std::move(formatter));
  }

 private:
  std::shared_ptr<spdlog::sinks::sink> inner_;
  std::shared_ptr<const Redactor> redactor_;
};

using RedactingSinkMt = RedactingSink<std::mutex>;
using RedactingSinkSt = RedactingSink<spdlog::details::null_mutex>;

}  // namespace od::infra::logging
