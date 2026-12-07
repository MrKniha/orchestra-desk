#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

namespace od::infra::net {

// Incremental Server-Sent Events parser (WHATWG HTML §9.2.6). Chunks may split anywhere, including inside a
// CRLF pair or a UTF-8 sequence. A trailing event without its blank line is discarded at end of stream.
struct SseEvent {
  std::string event = "message";
  std::string data;
  std::string id;
  std::optional<int> retryMs;
};

class SseParser {
 public:
  using Sink = std::function<void(SseEvent&&)>;

  explicit SseParser(std::size_t maxEventBytes = 16U * 1024U * 1024U) : maxEventBytes_(maxEventBytes) {}

  void feed(std::string_view chunk, const Sink& sink);
  [[nodiscard]] bool overflowed() const noexcept { return overflowed_; }  // an event exceeded the limit
  [[nodiscard]] const std::string& lastEventId() const noexcept { return lastEventId_; }

 private:
  void consume(std::string_view chunk, const Sink& sink);
  void line(const Sink& sink);

  std::size_t maxEventBytes_;
  std::string bomPrefix_;
  std::string line_;
  std::string data_;
  std::string event_;
  std::optional<int> retry_;
  std::string lastEventId_;
  bool pendingCr_ = false;
  bool started_ = false;  // BOM check done
  bool overflowed_ = false;
  bool skipping_ = false;  // dropping an oversized event until its blank line
};

// Incremental newline-delimited JSON parser. Blank lines are ignored; an invalid or oversized line is
// reported through `onError` and the parser continues with the next line.
class NdjsonParser {
 public:
  using ValueSink = std::function<void(nlohmann::json&&)>;
  using ErrorSink = std::function<void(const std::string&)>;

  explicit NdjsonParser(std::size_t maxLineBytes = 16U * 1024U * 1024U) : maxLineBytes_(maxLineBytes) {}

  void feed(std::string_view chunk, const ValueSink& onValue, const ErrorSink& onError);
  void finish(const ValueSink& onValue, const ErrorSink& onError);  // a last line without '\n'

 private:
  void line(const ValueSink& onValue, const ErrorSink& onError);

  std::size_t maxLineBytes_;
  std::string line_;
  bool skipping_ = false;
};

}  // namespace od::infra::net
