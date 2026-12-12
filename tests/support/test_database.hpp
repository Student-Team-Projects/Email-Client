#pragma once

#include <stdexcept>
#include <utility>

#include "storage/migrations.hpp"
#include "storage/sqlite.hpp"

namespace ec::test {

// An in-memory database with the current schema
inline storage::Database migrated_database() {
    auto db = storage::Database::open_in_memory();
    if (!db) throw std::runtime_error(db.error().message);
    if (auto r = storage::migrate(*db); !r) throw std::runtime_error(r.error().message);
    return std::move(*db);
}

}  // namespace ec::test
