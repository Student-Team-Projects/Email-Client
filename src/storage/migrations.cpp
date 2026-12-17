#include "storage/migrations.hpp"

#include <format>

#include "logging/log.hpp"

namespace ec::storage {

namespace {

// Never change a migration that has been released; add a new one instead.
//
// STRICT tables (SQLite 3.37+) reject values of the wrong type instead of
// storing them anyway. Times are Unix seconds. folders.special_use uses the
// codes from mail_repository.cpp (0 = none ... 6 = trash).
constexpr std::string_view schema_v1 = R"sql(
-- TODO: move passwords to the system keyring (libsecret); until then they are
-- stored here in plain text and the database file is readable only by its owner
CREATE TABLE accounts (
    id       INTEGER PRIMARY KEY,
    email    TEXT NOT NULL UNIQUE COLLATE NOCASE,
    password TEXT NOT NULL,
    imap_url TEXT NOT NULL,
    smtp_url TEXT NOT NULL
) STRICT;

CREATE TABLE folders (
    id           INTEGER PRIMARY KEY,
    account_id   INTEGER NOT NULL REFERENCES accounts (id) ON DELETE CASCADE,
    path         TEXT NOT NULL,
    display_name TEXT NOT NULL,
    special_use  INTEGER NOT NULL CHECK (special_use BETWEEN 0 AND 6),
    uid_validity INTEGER,
    uid_next     INTEGER,
    UNIQUE (account_id, path)
) STRICT;

-- to_addrs: the addresses separated by '\n' (an address never contains one)
CREATE TABLE messages (
    id        INTEGER PRIMARY KEY,
    folder_id INTEGER NOT NULL REFERENCES folders (id) ON DELETE CASCADE,
    uid       INTEGER NOT NULL,
    from_addr TEXT NOT NULL,
    to_addrs  TEXT NOT NULL,
    subject   TEXT NOT NULL,
    date      INTEGER NOT NULL,
    seen      INTEGER NOT NULL CHECK (seen IN (0, 1)),
    UNIQUE (folder_id, uid)
) STRICT;

-- The message list: newest first, ties by UID, read in pages
CREATE INDEX messages_by_date ON messages (folder_id, date DESC, uid DESC);

CREATE TABLE bodies (
    message_id INTEGER PRIMARY KEY REFERENCES messages (id) ON DELETE CASCADE,
    text       TEXT NOT NULL,
    html       TEXT,
    fetched_at INTEGER NOT NULL
) STRICT;
)sql";

// Passwords live in the system keyring (libsecret), never in the database:
// drops the plain-text column of version 1, and the passwords with it
constexpr std::string_view schema_v2 = R"sql(
ALTER TABLE accounts DROP COLUMN password;
)sql";

// HIGHESTMODSEQ of the folder at its last full sync (see MailSync): when the
// server still reports the same, the folder has not changed and is skipped
constexpr std::string_view schema_v3 = R"sql(
ALTER TABLE folders ADD COLUMN highest_modseq INTEGER;
)sql";

constexpr Migration migrations[] = {
    {1, schema_v1},
    {2, schema_v2},
    {3, schema_v3},
};

}  // namespace

std::span<const Migration> schema_migrations() {
    return migrations;
}

int latest_schema_version() {
    return migrations[std::size(migrations) - 1].version;
}

Result<int> schema_version(Database& db) {
    auto stmt = db.prepare("PRAGMA user_version");
    if (!stmt) return std::unexpected(stmt.error());
    auto row = stmt->step();
    if (!row) return std::unexpected(row.error());
    if (!*row) return fail(ErrorKind::Storage, "PRAGMA user_version returned nothing");
    return static_cast<int>(stmt->column_int64(0));
}

Result<> migrate(Database& db) {
    return migrate(db, schema_migrations());
}

Result<> migrate(Database& db, std::span<const Migration> list) {
    const int latest = list.empty() ? 0 : list.back().version;
    for (const auto& migration : list) {
        // The version is read inside the write transaction, so two connections
        // migrating at the same time do not both apply the same migration
        auto tx = Transaction::begin(db);
        if (!tx) return std::unexpected(tx.error());
        auto version = schema_version(db);
        if (!version) return std::unexpected(version.error());
        if (*version > latest) {
            return fail(ErrorKind::Storage,
                        std::format("the database has schema version {}, newer than {} known "
                                    "to this client; update the client",
                                    *version, latest));
        }
        if (*version >= migration.version) continue;
        if (*version != migration.version - 1) {
            return fail(ErrorKind::Storage,
                        std::format("no migration from schema version {}", *version));
        }

        if (auto r = db.exec(migration.sql); !r) {
            return fail(ErrorKind::Storage, std::format("migration to version {} failed: {}",
                                                        migration.version, r.error().message));
        }
        if (auto r = db.exec(std::format("PRAGMA user_version = {}", migration.version)); !r) {
            return r;
        }
        if (auto r = tx->commit(); !r) return r;
        log::info("storage: migrated the database to schema version {}", migration.version);
    }
    return {};
}

}  // namespace ec::storage
