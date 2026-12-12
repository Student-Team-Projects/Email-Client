#pragma once

// The schema of the mail database, versioned with PRAGMA user_version.

#include <span>
#include <string_view>

#include "core/error.hpp"
#include "storage/sqlite.hpp"

namespace ec::storage {

struct Migration {
    int version;           // the user_version after this migration: 1, 2, 3...
    std::string_view sql;  // may hold several statements
};

// The migrations of this client, oldest first
std::span<const Migration> schema_migrations();

// The version migrate() brings the database to
int latest_schema_version();

// Applies the missing migrations, each in its own transaction, so a failed one
// leaves the database at the previous version. A database newer than the
// newest migration (written by a newer client) is an error and is not touched.
Result<> migrate(Database& db);

// The same with a given list (sorted, versions from 1 without gaps); for tests
Result<> migrate(Database& db, std::span<const Migration> migrations);

// PRAGMA user_version; 0 for a new database
Result<int> schema_version(Database& db);

}  // namespace ec::storage
