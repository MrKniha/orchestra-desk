#include "od/core/util/Inbox.hpp"

#include <mutex>

#include <QMetaObject>
#include <QThread>

namespace od::core::util {

struct Inbox::Address::State {
  std::mutex mutex;
  Inbox* box = nullptr;  // null once the inbox is destroyed
  std::deque<std::function<void()>> queue;
};

bool Inbox::Address::post(std::function<void()> fn) const {
  if (!state_) {
    return false;
  }
  const std::lock_guard lock(state_->mutex);
  if (state_->box == nullptr) {
    return false;
  }
  const bool wake = state_->queue.empty();
  state_->queue.push_back(std::move(fn));
  if (wake) {
    // Under the lock, so the inbox cannot be destroyed between the check and the post. The string
    // form keeps the queued call entirely inside Qt.
    QMetaObject::invokeMethod(state_->box, "drain", Qt::QueuedConnection);
  }
  return true;
}

Inbox::Address Inbox::of(QObject* owner) {
  Q_ASSERT(owner->thread() == QThread::currentThread());
  auto* box = owner->findChild<Inbox*>(QString(), Qt::FindDirectChildrenOnly);
  if (box == nullptr) {
    box = new Inbox(owner);
  }
  return box->address_;
}

Inbox::Inbox(QObject* owner) : QObject(owner) {
  address_.state_ = std::make_shared<Address::State>();
  address_.state_->box = this;
}

Inbox::~Inbox() {
  std::deque<std::function<void()>> dropped;
  {
    const std::lock_guard lock(address_.state_->mutex);
    address_.state_->box = nullptr;
    dropped.swap(address_.state_->queue);
  }
}

void Inbox::drain() {
  std::deque<std::function<void()>> batch;
  {
    const std::lock_guard lock(address_.state_->mutex);
    batch.swap(address_.state_->queue);
  }
  for (auto& fn : batch) {
    fn();
  }
}

void handoffFence() {
  static std::mutex fence;
  const std::lock_guard guard(fence);
}

}  // namespace od::core::util
