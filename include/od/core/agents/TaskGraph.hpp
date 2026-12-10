#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace od::core::agents {

// Spec 9.5 task states. `Paused` is also what unfinished tasks become after a restart (never re-run on their own).
enum class TaskStatus : std::uint8_t { Pending, Running, Done, Failed, Cancelled, Paused, Blocked };

[[nodiscard]] std::string_view toString(TaskStatus s) noexcept;
[[nodiscard]] std::optional<TaskStatus> taskStatusFromString(std::string_view text) noexcept;
[[nodiscard]] bool isFinished(TaskStatus s) noexcept;  // done, failed, cancelled

struct Task {
  std::string id;
  std::string title;
  std::string description;
  int priority = 2;  // P0 (most urgent) .. P3
  std::vector<std::string> dependsOn;
  std::string assignee;  // agent id; empty = not assigned (the orchestrator does it itself)
  nlohmann::json input = nlohmann::json::object();
  nlohmann::json output = nlohmann::json::object();
  TaskStatus status = TaskStatus::Pending;
  int attempts = 0;
  int maxAttempts = 2;
  std::int64_t notBeforeMs = 0;  // retry backoff: not started before this monotonic time
  std::uint64_t readySeq = 0;    // FIFO order within a priority (fairness)
  std::int64_t createdUs = 0;
  std::int64_t updatedUs = 0;
};

// The DAG of a project's tasks (spec 9.5). Rejects unknown dependencies and cycles; hands out ready tasks by
// priority, first come first served within a priority.
class TaskGraph {
 public:
  // Throws std::invalid_argument: duplicate id, unknown dependency, self-dependency, priority outside 0..3.
  void add(Task task);
  // Replaces the dependencies; throws on unknown ids or when they would close a cycle (the graph is unchanged).
  void setDependencies(const std::string& id, std::vector<std::string> dependsOn);
  [[nodiscard]] bool wouldCycle(const std::string& id, const std::vector<std::string>& dependsOn) const;

  [[nodiscard]] Task* find(const std::string& id);
  [[nodiscard]] const Task* find(const std::string& id) const;
  [[nodiscard]] std::vector<const Task*> all() const;  // creation order
  [[nodiscard]] bool empty() const { return tasks_.empty(); }

  // Pending tasks whose dependencies are all done and whose backoff has passed, most urgent first.
  [[nodiscard]] std::vector<const Task*> ready(std::int64_t nowMs) const;
  // Pending tasks that can never run because a dependency failed or was cancelled.
  [[nodiscard]] std::vector<const Task*> stuck() const;
  // Moves a task to `status`; Pending gets a new place at the end of its priority's queue.
  void setStatus(const std::string& id, TaskStatus status);
  [[nodiscard]] std::size_t count(TaskStatus status) const;

 private:
  std::map<std::string, Task> tasks_;
  std::vector<std::string> order_;
  std::uint64_t nextSeq_ = 0;
};

}  // namespace od::core::agents
