#include "od/core/events/EventBus.hpp"

namespace od::core::events {

EventBus::EventBus(const util::IClock& clock, util::UuidV7Generator& ids, Sanitizer sanitizer, QObject* parent)
    : QObject(parent), clock_(clock), ids_(ids), sanitizer_(std::move(sanitizer)) {
  qRegisterMetaType<ActivityEvent>();
}

void EventBus::addSink(Sink sink) {
  const std::lock_guard lock(sinksMutex_);
  sinks_.push_back(std::move(sink));
}

ActivityEvent EventBus::publish(ActivityEvent event) {
  if (event.id.empty()) {
    event.id = ids_.next();
  }
  if (event.wallTimeUs == 0) {
    event.wallTimeUs = clock_.wallTimeUs();
    event.monotonicTimeUs = clock_.monotonicTimeUs();
  }
  event.seq = 0;
  if (event.type == EventType::ModelReasoned) {
    // Spec 5.7.3: only a neutral marker; reasoning content is never stored or shown.
    event.inputJson.clear();
    event.outputJson.clear();
  }
  if (sanitizer_) {
    event.summary = sanitizer_(event.summary);
    event.inputJson = sanitizer_(event.inputJson);
    event.outputJson = sanitizer_(event.outputJson);
  }
  {
    const std::lock_guard lock(sinksMutex_);
    for (const auto& sink : sinks_) {
      sink(event);
    }
  }
  emit published(event);
  return event;
}

}  // namespace od::core::events
