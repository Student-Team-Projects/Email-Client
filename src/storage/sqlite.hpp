#pragma once

// Thin RAII wrappers over the SQLite C API.
//
// Threads: a Database (and every Statement, Transaction and repository using
// it) belongs to one thread. None of them is thread-safe. Each thread that
// needs the database opens its own connection with Database::open; file
// databases use WAL, so a reader on one connection does not block a writer on
// another (and the other way round).
//
// sqlite3.h is not included here, so modules using storage do not see the C API.

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>

#include "core/error.hpp"

struct sqlite3;
struct sqlite3_stmt;

namespace ec::storage {

// A prepared statement. Parameters are numbered from 1, result columns from 0
// (as in SQLite).
//
// bind() returns *this so calls can be chained; a failed bind is reported by
// the next step(), which then does not run the statement.
class Statement {
public:
    Statement(Statement&& other) noexcept;
    Statement& operator=(Statement&& other) noexcept;
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;
    ~Statement();

    Statement& bind(int index, int value) { return bind(index, std::int64_t{value}); }
    Statement& bind(int index, std::int64_t value);
    Statement& bind(int index, std::uint32_t value) { return bind(index, std::int64_t{value}); }
    Statement& bind(int index, std::string_view text);
    Statement& bind(int index, std::nullopt_t);

    template <class T>
    Statement& bind(int index, const std::optional<T>& value) {
        return value ? bind(index, *value) : bind(index, std::nullopt);
    }

    // true: a row is available through the column getters; false: done
    Result<bool> step();

    // Runs a statement that returns no rows (or ignores them) to completion
    Result<> run();

    // Makes the statement ready to run again and clears the bindings. Also ends
    // the read it may still hold open, so a statement kept around must be reset
    // after use (StatementCache does it).
    void reset();

    bool is_null(int column) const;
    std::int64_t column_int64(int column) const;
    std::string column_text(int column) const;  // "" for NULL
    std::optional<std::int64_t> column_optional_int64(int column) const;
    std::optional<std::string> column_optional_text(int column) const;

private:
    friend class Database;
    explicit Statement(sqlite3_stmt* stmt) : stmt_(stmt) {}
    Statement& check_bind(int code);

    sqlite3_stmt* stmt_ = nullptr;
    std::optional<Error> bind_error_;
};

class Database {
public:
    // Opens (creating if needed, with permissions 0600) a database file in WAL mode
    static Result<Database> open(const std::filesystem::path& file);
    // A private database that lives only as long as this object
    static Result<Database> open_in_memory();

    Database(Database&& other) noexcept;
    Database& operator=(Database&& other) noexcept;
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;
    ~Database();

    // Runs one or more statements separated by ';', without parameters
    Result<> exec(std::string_view sql);
    // Exactly one statement
    Result<Statement> prepare(std::string_view sql);

    // Rows changed by the last INSERT, UPDATE or DELETE
    std::int64_t changes() const;
    bool in_transaction() const;
    // Extended result code of the last failed call (SQLITE_CONSTRAINT_UNIQUE...),
    // for the repositories to tell constraint violations from other failures
    int last_error_code() const;

private:
    explicit Database(sqlite3* db) : db_(db) {}
    static Result<Database> open_with(const std::string& name, bool file);

    sqlite3* db_ = nullptr;
};

// Rolls back unless committed. Nests: inside another transaction it becomes a
// savepoint, so a repository method can run inside a bigger transaction of the
// caller and still be atomic on its own.
//
//   auto tx = Transaction::begin(db);
//   if (!tx) return std::unexpected(tx.error());
//   ... writes ...
//   return tx->commit();
class Transaction {
public:
    // BEGIN IMMEDIATE: takes the write lock right away, so the transaction
    // cannot fail half-way because another connection wrote in the meantime
    static Result<Transaction> begin(Database& db);

    Transaction(Transaction&& other) noexcept;
    Transaction& operator=(Transaction&&) = delete;
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
    ~Transaction();

    Result<> commit();

private:
    Transaction(Database& db, bool savepoint) : db_(&db), savepoint_(savepoint) {}
    void rollback();

    Database* db_;
    bool savepoint_;
};

// A statement from a StatementCache, in use. Resets it when it goes out of scope.
class CachedStatement {
public:
    explicit CachedStatement(Statement& stmt) : stmt_(&stmt) {}
    CachedStatement(CachedStatement&& other) noexcept : stmt_(other.stmt_) {
        other.stmt_ = nullptr;
    }
    CachedStatement& operator=(CachedStatement&&) = delete;
    CachedStatement(const CachedStatement&) = delete;
    CachedStatement& operator=(const CachedStatement&) = delete;
    ~CachedStatement() {
        if (stmt_ != nullptr) stmt_->reset();
    }

    Statement& operator*() const { return *stmt_; }
    Statement* operator->() const { return stmt_; }

private:
    Statement* stmt_;
};

// Prepares each SQL text once, on first use, and keeps it for the lifetime of
// the cache. Must be destroyed before its Database.
class StatementCache {
public:
    explicit StatementCache(Database& db) : db_(&db) {}

    Result<CachedStatement> get(std::string_view sql);

private:
    Database* db_;
    std::map<std::string, Statement, std::less<>> statements_;
};

}  // namespace ec::storage
