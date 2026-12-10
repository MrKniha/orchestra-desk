#include "od/core/agents/TaskGraph.hpp"

#include <algorithm>
#include <array>
#include <functional>
#include <set>
#include <stdexcept>
#include <utility>

namespace od::core::agents {

namespace {

constexpr std::array<std::pair<TaskStatus, std::string_view>, 7> kStatuses{{
    {TaskStatus::Pending, "pending"},
    {TaskStatus::Running, "running"},
    {TaskStatus::Done, "done"},
    {TaskStatus::Failed, "failed"},
    {TaskStatus::Cancelled, "cancelled"},
    {TaskStatus::Paused, "paused"},
    {TaskStatus::Blocked, "blocked"},
}};

}  // namespace

std::string_view toString(TaskStatus s) noexcept {
  for (const auto& [k, v] : kStatuses) {
    if (k == s) return v;
  }
  return "pending";
}

std::optional<TaskStatus> taskStatusFromString(std::string_view text) noexcept {
  for (const auto& [k, v] : kStatuses) {
    if (v == text) return k;
  }
  return std::nullopt;
}

bool isFinished(TaskStatus s) noexcept {
  return s == TaskStatus::Done || s == TaskStatus::Failed || s == TaskStatus::Cancelled;
}

void TaskGraph::add(Task task) {
  if (task.id.empty() || tasks_.contains(task.id)) {
    throw std::invalid_argument("duplicate or empty task id: " + task.id);
  }
  if (task.priority < 0 || task.priority > 3) {
    throw std::invalid_argument("priority must be 0 (P0) .. 3 (P3)");
  }
  for (const auto& d : task.dependsOn) {
    if (d == task.id) {
      throw std::invalid_argument("a task cannot depend on itself");
    }
    if (!tasks_.contains(d)) {
      throw std::invalid_argument("unknown dependency: " + d);
    }
  }
  std::sort(task.dependsOn.begin(), task.dependsOn.end());
  task.dependsOn.erase(std::unique(task.dependsOn.begin(), task.dependsOn.end()), task.dependsOn.end());
  task.readySeq = ++nextSeq_;
  order_.push_back(task.id);
  const std::string id = task.id;
  tasks_.emplace(id, std::move(task));
}

bool TaskGraph::wouldCycle(const std::string& id, const std::vector<std::string>& dependsOn) const {
  // A cycle exists if `id` is reachable from any new dependency.
  std::set<std::string> seen;
  std::function<bool(const std::string&)> reaches = [&](const std::string& from) {
    if (from == id) return true;
    if (!seen.insert(from).second) return false;
    const auto it = tasks_.find(from);
    if (it == tasks_.end()) return false;
    return std::any_of(it->second.dependsOn.begin(), it->second.dependsOn.end(), reaches);
  };
  return std::any_of(dependsOn.begin(), dependsOn.end(), reaches);
}

void TaskGraph::setDependencies(const std::string& id, std::vector<std::string> dependsOn) {
  Task* t = find(id);
  if (t == nullptr) {
    throw std::invalid_argument("unknown task: " + id);
  }
  for (const auto& d : dependsOn) {
    if (!tasks_.contains(d)) {
      throw std::invalid_argument("unknown dependency: " + d);
    }
  }
  if (wouldCycle(id, dependsOn)) {
    throw std::invalid_argument("these dependencies would create a cycle");
  }
  std::sort(dependsOn.begin(), dependsOn.end());
  dependsOn.erase(std::unique(dependsOn.begin(), dependsOn.end()), dependsOn.end());
  t->dependsOn = std::move(dependsOn);
}

Task* TaskGraph::find(const std::string& id) {
  const auto it = tasks_.find(id);
  return it == tasks_.end() ? nullptr : &it->second;
}

const Task* TaskGraph::find(const std::string& id) const {
  const auto it = tasks_.find(id);
  return it == tasks_.end() ? nullptr : &it->second;
}

std::vector<const Task*> TaskGraph::all() const {
  std::vector<const Task*> out;
  out.reserve(order_.size());
  for (const auto& id : order_) out.push_back(&tasks_.at(id));
  return out;
}

std::vector<const Task*> TaskGraph::ready(std::int64_t nowMs) const {
  std::vector<const Task*> out;
  for (const auto& [id, t] : tasks_) {
    if (t.status != TaskStatus::Pending || t.notBeforeMs > nowMs) continue;
    const bool depsDone = std::all_of(t.dependsOn.begin(), t.dependsOn.end(),
                                      [this](const std::string& d) { return tasks_.at(d).status == TaskStatus::Done; });
    if (depsDone) out.push_back(&t);
  }
  std::sort(out.begin(), out.end(), [](const Task* a, const Task* b) {
    return a->priority != b->priority ? a->priority < b->priority : a->readySeq < b->readySeq;
  });
  return out;
}

std::vector<const Task*> TaskGraph::stuck() const {
  std::vector<const Task*> out;
  for (const auto& id : order_) {
    const Task& t = tasks_.at(id);
    if (t.status != TaskStatus::Pending) continue;
    if (std::any_of(t.dependsOn.begin(), t.dependsOn.end(), [this](const std::string& d) {
          const auto s = tasks_.at(d).status;
          return s == TaskStatus::Failed || s == TaskStatus::Cancelled;
        })) {
      out.push_back(&t);
    }
  }
  return out;
}

void TaskGraph::setStatus(const std::string& id, TaskStatus status) {
  Task* t = find(id);
  if (t == nullptr) {
    throw std::invalid_argument("unknown task: " + id);
  }
  if (status == TaskStatus::Pending && t->status != TaskStatus::Pending) {
    t->readySeq = ++nextSeq_;
  }
  t->status = status;
}

std::size_t TaskGraph::count(TaskStatus status) const {
  return static_cast<std::size_t>(
      std::count_if(tasks_.begin(), tasks_.end(), [status](const auto& kv) { return kv.second.status == status; }));
}

}  // namespace od::core::agents
