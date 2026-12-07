#pragma once

#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <QObject>

#include "od/core/events/ActivityEvent.hpp"
#include "od/core/util/Clock.hpp"
#include "od/core/util/Uuid.hpp"

Q_DECLARE_METATYPE(od::core::events::ActivityEvent)

namespace od::core::events {

// Central publish point for ActivityEvents (ADR-0003). publish() is thread-safe.
// Order per event: assign id/timestamps -> sanitize (redact secrets) -> sinks (persistence) -> signal.
// Receivers in other threads get published() through Qt::QueuedConnection automatically.
class EventBus final : public QObject {
  Q_OBJECT

 public:
  using Sanitizer = std::function<std::string(std::string_view)>;
  using Sink = std::function<void(const ActivityEvent&)>;

  EventBus(const util::IClock& clock, util::UuidV7Generator& ids, Sanitizer sanitizer, QObject* parent = nullptr);

  void addSink(Sink sink);

  // Returns the event as published (with id, timestamps and redacted payloads).
  ActivityEvent publish(ActivityEvent event);

 signals:
  void published(const od::core::events::ActivityEvent& event);

 private:
  const util::IClock& clock_;
  util::UuidV7Generator& ids_;
  Sanitizer sanitizer_;
  std::mutex sinksMutex_;
  std::vector<Sink> sinks_;
};

}  // namespace od::core::events
