#pragma once

#include <deque>
#include <functional>
#include <memory>
#include <mutex>

#include <QObject>

namespace od::core::util {

// Runs closures on the thread of the object that owns the inbox, in the order they were posted.
//
// Use this instead of QMetaObject::invokeMethod(obj, lambda) for cross-thread hand-offs. The closures
// pass through a std::mutex, so ThreadSanitizer sees the hand-off even when Qt is not instrumented
// (with a lambda, Qt's own event-queue lock is the only edge, and TSan cannot see it).
class Inbox final : public QObject {
  Q_OBJECT

 public:
  // Thread-safe sending side. Stays valid after the inbox is gone; posts then do nothing.
  class Address {
   public:
    // Any thread. False when the inbox no longer exists; fn is then dropped on the calling thread.
    bool post(std::function<void()> fn) const;
    explicit operator bool() const { return state_ != nullptr; }

   private:
    friend class Inbox;
    struct State;
    std::shared_ptr<State> state_;
  };

  // Owner's thread. Returns the owner's inbox, creating it as a child on first use, so it lives on
  // the owner's thread and dies with the owner (pending closures are dropped).
  static Address of(QObject* owner);

  ~Inbox() override;

 private:
  explicit Inbox(QObject* owner);
  Q_INVOKABLE void drain();

  Address address_;
};

// Call on the sending thread after building a task and again first thing in the task, before it reads its captures.
// QThreadPool hands queued tasks to a busy worker through futexes that ThreadSanitizer cannot see; this std::mutex
// makes that hand-off visible. Costs one uncontended lock.
void handoffFence();

}  // namespace od::core::util
