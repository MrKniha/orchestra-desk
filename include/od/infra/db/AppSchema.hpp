#pragma once

#include <span>

#include "od/infra/db/Database.hpp"

namespace od::infra::db {

// Versioned migrations of the global app.db (AppDataLocation). Never edit a released
// migration: append a new one. Project databases (project.db) get their own list in M7.
[[nodiscard]] std::span<const Migration> appMigrations();

}  // namespace od::infra::db
