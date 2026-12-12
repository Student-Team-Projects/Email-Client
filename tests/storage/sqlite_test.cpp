#include "storage/sqlite.hpp"

#include <gtest/gtest.h>

namespace ec::storage {
namespace {

Database open_db() {
    auto db = Database::open_in_memory();
    if (!db) throw std::runtime_error(db.error().message);
    return std::move(*db);
}

std::int64_t count_rows(Database& db) {
    auto stmt = db.prepare("SELECT count(*) FROM t");
    EXPECT_TRUE(stmt.has_value());
    EXPECT_EQ(stmt->step(), true);
    return stmt->column_int64(0);
}

TEST(SqliteTest, BindsParametersAndReadsColumns) {
    auto db = open_db();
    ASSERT_TRUE(db.exec("CREATE TABLE t (i INTEGER, u INTEGER, s TEXT)"));

    auto insert = db.prepare("INSERT INTO t VALUES (?, ?, ?)");
    ASSERT_TRUE(insert);
    insert->bind(1, std::int64_t{-5'000'000'000})
        .bind(2, std::uint32_t{4'000'000'000})
        .bind(3, "zażółć");
    EXPECT_TRUE(insert->run());

    auto select = db.prepare("SELECT i, u, s FROM t");
    ASSERT_TRUE(select);
    ASSERT_EQ(select->step(), true);
    EXPECT_EQ(select->column_int64(0), -5'000'000'000);
    EXPECT_EQ(select->column_int64(1), 4'000'000'000);
    EXPECT_EQ(select->column_text(2), "zażółć");
    EXPECT_EQ(select->step(), false);
}

TEST(SqliteTest, TextMayContainNulBytes) {
    auto db = open_db();
    auto stmt = db.prepare("SELECT ?");
    ASSERT_TRUE(stmt);
    const std::string text("a\0b", 3);
    stmt->bind(1, text);
    ASSERT_EQ(stmt->step(), true);
    EXPECT_EQ(stmt->column_text(0), text);
}

TEST(SqliteTest, BindsNullAndOptionals) {
    auto db = open_db();
    auto stmt = db.prepare("SELECT ?, ?, ?, ?");
    ASSERT_TRUE(stmt);
    stmt->bind(1, std::nullopt)
        .bind(2, std::optional<std::string>{})
        .bind(3, std::optional<std::string>{"x"})
        .bind(4, std::optional<std::int64_t>{7});
    ASSERT_EQ(stmt->step(), true);

    EXPECT_TRUE(stmt->is_null(0));
    EXPECT_EQ(stmt->column_optional_text(0), std::nullopt);
    EXPECT_EQ(stmt->column_text(0), "");
    EXPECT_EQ(stmt->column_optional_int64(0), std::nullopt);
    EXPECT_EQ(stmt->column_optional_text(1), std::nullopt);
    EXPECT_EQ(stmt->column_optional_text(2), "x");
    EXPECT_FALSE(stmt->is_null(3));
    EXPECT_EQ(stmt->column_optional_int64(3), 7);
}

TEST(SqliteTest, ResetAllowsRunningAgainWithNewBindings) {
    auto db = open_db();
    auto stmt = db.prepare("SELECT ?");
    ASSERT_TRUE(stmt);
    for (int i = 0; i < 3; ++i) {
        stmt->bind(1, i);
        ASSERT_EQ(stmt->step(), true);
        EXPECT_EQ(stmt->column_int64(0), i);
        stmt->reset();
    }
    // reset() also cleared the binding
    ASSERT_EQ(stmt->step(), true);
    EXPECT_TRUE(stmt->is_null(0));
}

TEST(SqliteTest, SyntaxErrorIsAStorageError) {
    auto db = open_db();

    auto stmt = db.prepare("SELEC 1");
    ASSERT_FALSE(stmt);
    EXPECT_EQ(stmt.error().kind, ErrorKind::Storage);
    EXPECT_NE(stmt.error().message.find("syntax error"), std::string::npos);

    auto exec = db.exec("CREATE TABL t (x)");
    ASSERT_FALSE(exec);
    EXPECT_EQ(exec.error().kind, ErrorKind::Storage);
}

TEST(SqliteTest, PrepareRejectsMoreThanOneStatement) {
    auto db = open_db();
    auto stmt = db.prepare("SELECT 1; SELECT 2");
    ASSERT_FALSE(stmt);
    EXPECT_EQ(stmt.error().kind, ErrorKind::Storage);
}

TEST(SqliteTest, BindOutOfRangeIsReportedByStep) {
    auto db = open_db();
    auto stmt = db.prepare("SELECT ?");
    ASSERT_TRUE(stmt);
    stmt->bind(5, 1);
    auto row = stmt->step();
    ASSERT_FALSE(row);
    EXPECT_EQ(row.error().kind, ErrorKind::Storage);
}

TEST(SqliteTest, ConstraintViolationIsAStorageError) {
    auto db = open_db();
    ASSERT_TRUE(db.exec("CREATE TABLE t (x INTEGER NOT NULL)"));
    auto stmt = db.prepare("INSERT INTO t VALUES (NULL)");
    ASSERT_TRUE(stmt);
    auto r = stmt->run();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().kind, ErrorKind::Storage);
}

TEST(SqliteTest, ForeignKeysAreEnforced) {
    auto db = open_db();
    ASSERT_TRUE(
        db.exec("CREATE TABLE p (id INTEGER PRIMARY KEY);"
                "CREATE TABLE c (p INTEGER REFERENCES p (id))"));
    EXPECT_FALSE(db.exec("INSERT INTO c VALUES (1)"));
}

TEST(SqliteTest, CommittedTransactionIsKept) {
    auto db = open_db();
    ASSERT_TRUE(db.exec("CREATE TABLE t (x)"));
    {
        auto tx = Transaction::begin(db);
        ASSERT_TRUE(tx);
        EXPECT_TRUE(db.in_transaction());
        ASSERT_TRUE(db.exec("INSERT INTO t VALUES (1)"));
        EXPECT_TRUE(tx->commit());
    }
    EXPECT_FALSE(db.in_transaction());
    EXPECT_EQ(count_rows(db), 1);
}

TEST(SqliteTest, TransactionWithoutCommitIsRolledBack) {
    auto db = open_db();
    ASSERT_TRUE(db.exec("CREATE TABLE t (x)"));
    {
        auto tx = Transaction::begin(db);
        ASSERT_TRUE(tx);
        ASSERT_TRUE(db.exec("INSERT INTO t VALUES (1)"));
    }
    EXPECT_FALSE(db.in_transaction());
    EXPECT_EQ(count_rows(db), 0);
}

TEST(SqliteTest, NestedTransactionRollsBackOnlyItsOwnChanges) {
    auto db = open_db();
    ASSERT_TRUE(db.exec("CREATE TABLE t (x)"));
    {
        auto outer = Transaction::begin(db);
        ASSERT_TRUE(outer);
        ASSERT_TRUE(db.exec("INSERT INTO t VALUES (1)"));
        {
            auto inner = Transaction::begin(db);
            ASSERT_TRUE(inner);
            ASSERT_TRUE(db.exec("INSERT INTO t VALUES (2)"));
        }
        {
            auto inner = Transaction::begin(db);
            ASSERT_TRUE(inner);
            ASSERT_TRUE(db.exec("INSERT INTO t VALUES (3)"));
            ASSERT_TRUE(inner->commit());
        }
        EXPECT_TRUE(db.in_transaction());
        ASSERT_TRUE(outer->commit());
    }
    EXPECT_EQ(count_rows(db), 2);
}

TEST(SqliteTest, StatementCachePreparesOnceAndResetsAfterUse) {
    auto db = open_db();
    StatementCache cache(db);
    Statement* first = nullptr;
    {
        auto stmt = cache.get("SELECT ?");
        ASSERT_TRUE(stmt);
        first = &**stmt;
        (*stmt)->bind(1, 1);
        ASSERT_EQ((*stmt)->step(), true);
    }
    auto stmt = cache.get("SELECT ?");
    ASSERT_TRUE(stmt);
    EXPECT_EQ(&**stmt, first);
    // Reset when the first use ended: runs from the start, without the old binding
    ASSERT_EQ((*stmt)->step(), true);
    EXPECT_TRUE((*stmt)->is_null(0));
}

TEST(SqliteTest, DatabaseAndStatementCanBeMoved) {
    auto db = open_db();
    auto stmt = db.prepare("SELECT 42");
    ASSERT_TRUE(stmt);
    Database moved_db = std::move(db);
    Statement moved = std::move(*stmt);
    ASSERT_EQ(moved.step(), true);
    EXPECT_EQ(moved.column_int64(0), 42);
}

}  // namespace
}  // namespace ec::storage
