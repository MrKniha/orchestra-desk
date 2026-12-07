#include "od/infra/net/StreamParsers.hpp"

#include <algorithm>
#include <charconv>

namespace od::infra::net {

namespace {

bool allDigits(std::string_view s) {
  return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

}  // namespace

void SseParser::feed(std::string_view chunk, const Sink& sink) {
  // A UTF-8 BOM may only appear at the very start of the stream and may itself arrive split.
  static constexpr std::string_view kBom = "\xEF\xBB\xBF";
  while (!started_ && !chunk.empty()) {
    bomPrefix_.push_back(chunk.front());
    chunk.remove_prefix(1);
    if (kBom.substr(0, bomPrefix_.size()) != bomPrefix_) {
      started_ = true;
      const std::string head = std::move(bomPrefix_);
      bomPrefix_.clear();
      consume(head, sink);
    } else if (bomPrefix_.size() == kBom.size()) {
      started_ = true;
      bomPrefix_.clear();
    }
  }
  consume(chunk, sink);
}

void SseParser::consume(std::string_view chunk, const Sink& sink) {
  for (const char c : chunk) {
    if (pendingCr_) {
      pendingCr_ = false;
      if (c == '\n') {
        continue;
      }
    }
    if (c == '\r' || c == '\n') {
      pendingCr_ = (c == '\r');
      line(sink);
      line_.clear();
      continue;
    }
    if (skipping_) {
      continue;
    }
    line_.push_back(c);
    if (line_.size() + data_.size() > maxEventBytes_) {
      overflowed_ = true;
      skipping_ = true;
      line_.clear();
      data_.clear();
    }
  }
}

void SseParser::line(const Sink& sink) {
  if (line_.empty()) {
    // Blank line: dispatch.
    if (skipping_) {
      skipping_ = false;
    } else if (!data_.empty()) {
      SseEvent e;
      if (!event_.empty()) {
        e.event = std::move(event_);
      }
      data_.pop_back();  // trailing '\n'
      e.data = std::move(data_);
      e.id = lastEventId_;
      e.retryMs = retry_;
      sink(std::move(e));
    }
    data_.clear();
    event_.clear();
    retry_.reset();
    return;
  }
  if (skipping_ || line_.front() == ':') {
    return;  // comment
  }
  const auto colon = line_.find(':');
  const std::string_view field = std::string_view(line_).substr(0, colon);
  std::string_view value;
  if (colon != std::string::npos) {
    value = std::string_view(line_).substr(colon + 1);
    if (!value.empty() && value.front() == ' ') {
      value.remove_prefix(1);
    }
  }
  if (field == "data") {
    data_.append(value);
    data_.push_back('\n');
  } else if (field == "event") {
    event_.assign(value);
  } else if (field == "id") {
    if (value.find('\0') == std::string_view::npos) {
      lastEventId_.assign(value);
    }
  } else if (field == "retry" && allDigits(value)) {
    int ms = 0;
    if (std::from_chars(value.data(), value.data() + value.size(), ms).ec == std::errc{}) {
      retry_ = ms;
    }
  }
}

void NdjsonParser::feed(std::string_view chunk, const ValueSink& onValue, const ErrorSink& onError) {
  while (!chunk.empty()) {
    const auto nl = chunk.find('\n');
    const std::string_view part = chunk.substr(0, nl);
    if (!skipping_) {
      if (line_.size() + part.size() > maxLineBytes_) {
        onError("line exceeds " + std::to_string(maxLineBytes_) + " bytes");
        line_.clear();
        skipping_ = true;
      } else {
        line_.append(part);
      }
    }
    if (nl == std::string_view::npos) {
      return;
    }
    if (skipping_) {
      skipping_ = false;
    } else {
      line(onValue, onError);
    }
    line_.clear();
    chunk.remove_prefix(nl + 1);
  }
}

void NdjsonParser::finish(const ValueSink& onValue, const ErrorSink& onError) {
  if (!skipping_) {
    line(onValue, onError);
  }
  line_.clear();
  skipping_ = false;
}

void NdjsonParser::line(const ValueSink& onValue, const ErrorSink& onError) {
  std::string_view text = line_;
  while (!text.empty() && (text.back() == '\r' || text.back() == ' ' || text.back() == '\t')) {
    text.remove_suffix(1);
  }
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
    text.remove_prefix(1);
  }
  if (text.empty()) {
    return;
  }
  auto value = nlohmann::json::parse(text, nullptr, false);
  if (value.is_discarded()) {
    onError("invalid JSON line: " + std::string(text.substr(0, 80)));
    return;
  }
  onValue(std::move(value));
}

}  // namespace od::infra::net
