#include "storage/migrations.hpp"

#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace ec::storage {
namespace {

Database open_db() {
    auto db = Database::open_in_memory();
    if (!db) throw std::runtime_error(db.error().message);
    return std::move(*db);
}

bool table_exists(Database& db, std::string_view name) {
    auto stmt = db.prepare("SELECT 1 FROM sqlite_schema WHERE type = 'table' AND name = ?");
    EXPECT_TRUE(stmt);
    stmt->bind(1, name);
    return stmt->step().value_or(false);
}

TEST(MigrationsTest, MigratesANewDatabaseToTheLatestVersion) {
    auto db = open_db();
    EXPECT_EQ(schema_version(db), 0);

    ASSERT_TRUE(migrate(db));

    EXPECT_EQ(schema_version(db), latest_schema_version());
    for (auto table : {"accounts", "folders", "messages", "bodies"}) {
        EXPECT_TRUE(table_exists(db, table)) << table;
    }
}

TEST(MigrationsTest, MigratingAgainChangesNothing) {
    auto db = open_db();
    ASSERT_TRUE(migrate(db));
    ASSERT_TRUE(
        db.exec("INSERT INTO accounts (email, imap_url, smtp_url) VALUES ('a@b', 'i', 's')"));

    EXPECT_TRUE(migrate(db));

    EXPECT_EQ(schema_version(db), latest_schema_version());
    auto stmt = db.prepare("SELECT count(*) FROM accounts");
    ASSERT_TRUE(stmt);
    ASSERT_EQ(stmt->step(), true);
    EXPECT_EQ(stmt->column_int64(0), 1);
}

TEST(MigrationsTest, Version2RemovesThePasswordsAndKeepsTheAccounts) {
    auto db = open_db();
    ASSERT_TRUE(migrate(db, schema_migrations().first(1)));
    ASSERT_TRUE(
        db.exec("INSERT INTO accounts (email, password, imap_url, smtp_url) "
                "VALUES ('a@b', 'secret', 'i', 's')"));

    ASSERT_TRUE(migrate(db));

    auto columns = db.prepare("SELECT name FROM pragma_table_info('accounts') ORDER BY cid");
    ASSERT_TRUE(columns);
    std::vector<std::string> names;
    while (columns->step().value_or(false)) names.push_back(columns->column_text(0));
    EXPECT_EQ(names, (std::vector<std::string>{"id", "email", "imap_url", "smtp_url"}));
    auto email = db.prepare("SELECT email FROM accounts");
    ASSERT_TRUE(email);
    ASSERT_EQ(email->step(), true);
    EXPECT_EQ(email->column_text(0), "a@b");
}

TEST(MigrationsTest, RefusesADatabaseNewerThanTheClient) {
    auto db = open_db();
    ASSERT_TRUE(db.exec("PRAGMA user_version = 99"));

    auto r = migrate(db);

    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().kind, ErrorKind::Storage);
    EXPECT_EQ(schema_version(db), 99);
    EXPECT_FALSE(table_exists(db, "accounts"));
}

TEST(MigrationsTest, AppliesOnlyTheMissingMigrations) {
    auto db = open_db();
    const Migration first[] = {{1, "CREATE TABLE a (x)"}};
    ASSERT_TRUE(migrate(db, first));

    const Migration both[] = {{1, "CREATE TABLE a (x)"}, {2, "CREATE TABLE b (x)"}};
    ASSERT_TRUE(migrate(db, both));  // would fail if it created a again

    EXPECT_EQ(schema_version(db), 2);
    EXPECT_TRUE(table_exists(db, "b"));
}

TEST(MigrationsTest, FailedMigrationLeavesThePreviousVersion) {
    auto db = open_db();
    const Migration migrations[] = {
        {1, "CREATE TABLE a (x)"},
        {2, "CREATE TABLE b (x); CREATE TABLE c (x; CREATE TABLE d (x)"},
    };

    auto r = migrate(db, migrations);

    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().kind, ErrorKind::Storage);
    EXPECT_EQ(schema_version(db), 1);
    EXPECT_TRUE(table_exists(db, "a"));
    EXPECT_FALSE(table_exists(db, "b"));
    EXPECT_FALSE(db.in_transaction());
}

TEST(MigrationsTest, SchemaMigrationsAreNumberedFromOneWithoutGaps) {
    int expected = 1;
    for (const auto& migration : schema_migrations()) {
        EXPECT_EQ(migration.version, expected++);
    }
    EXPECT_EQ(latest_schema_version(), expected - 1);
}

}  // namespace
}  // namespace ec::storage
