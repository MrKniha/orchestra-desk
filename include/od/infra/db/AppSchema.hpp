#pragma once

#include <span>

#include "od/infra/db/Database.hpp"

namespace od::infra::db {

// Versioned migrations of the global app.db (AppDataLocation). Never edit a released
// migration: append a new one.
[[nodiscard]] std::span<const Migration> appMigrations();
// Migrations of a project's project.db (spec 9.2).
[[nodiscard]] std::span<const Migration> projectMigrations();

}  // namespace od::infra::db
