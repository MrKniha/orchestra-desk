#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "od/core/events/ActivityEvent.hpp"
#include "od/infra/db/Database.hpp"

namespace od::infra::db {

struct ActivityPageQuery {
  std::string projectId{};
  std::optional<std::string> agentId{};
  std::optional<std::string> taskId{};
  std::optional<std::int64_t> beforeSeq{};  // cursor: return events with seq < beforeSeq
  int limit = 200;
};

// SQL for the events table. Stateless: callers pass the connection of their own thread.
class ActivityRepository {
 public:
  static void insert(Database& db, const core::events::ActivityEvent& event);
  // Newest first.
  [[nodiscard]] static std::vector<core::events::ActivityEvent> page(Database& db, const ActivityPageQuery& query);
  [[nodiscard]] static std::int64_t count(Database& db, const std::string& projectId);
};

}  // namespace od::infra::db
