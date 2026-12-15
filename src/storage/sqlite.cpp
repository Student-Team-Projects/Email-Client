#include "storage/sqlite.hpp"

#include <cctype>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <format>
#include <sqlite3.h>
#include <unistd.h>
#include <utility>

#include "logging/log.hpp"

namespace ec::storage {

namespace {

constexpr int busy_timeout_ms = 5000;

std::unexpected<Error> sqlite_fail(sqlite3* db, std::string_view what) {
    return fail(ErrorKind::Storage, std::format("{}: {}", what, sqlite3_errmsg(db)));
}

bool is_blank(std::string_view text) {
    for (char c : text) {
        if (std::isspace(static_cast<unsigned char>(c)) == 0) return false;
    }
    return true;
}

// SQLite creates a missing database file with 0644 (minus umask), and the
// database holds passwords, so create it first with 0600. The -wal and -shm
// files get the permissions of the database file.
Result<> create_private_file(const std::filesystem::path& file) {
    const int fd = ::open(file.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd >= 0) {
        ::close(fd);
        return {};
    }
    if (errno == EEXIST) return {};
    return fail(ErrorKind::Storage,
                std::format("cannot create {}: {}", file.string(), std::strerror(errno)));
}

}  // namespace

// == Statement ==============================================================

Statement::Statement(Statement&& other) noexcept
    : stmt_(std::exchange(other.stmt_, nullptr)), bind_error_(std::move(other.bind_error_)) {}

Statement& Statement::operator=(Statement&& other) noexcept {
    if (this != &other) {
        sqlite3_finalize(stmt_);
        stmt_ = std::exchange(other.stmt_, nullptr);
        bind_error_ = std::move(other.bind_error_);
    }
    return *this;
}

Statement::~Statement() {
    sqlite3_finalize(stmt_);
}

Statement& Statement::check_bind(int code) {
    if (code != SQLITE_OK && !bind_error_) {
        bind_error_ = Error{ErrorKind::Storage,
                            std::format("bind: {}", sqlite3_errmsg(sqlite3_db_handle(stmt_)))};
    }
    return *this;
}

Statement& Statement::bind(int index, std::int64_t value) {
    return check_bind(sqlite3_bind_int64(stmt_, index, value));
}

Statement& Statement::bind(int index, std::string_view text) {
    return check_bind(
        sqlite3_bind_text64(stmt_, index, text.data(), text.size(), SQLITE_TRANSIENT, SQLITE_UTF8));
}

Statement& Statement::bind(int index, std::nullopt_t) {
    return check_bind(sqlite3_bind_null(stmt_, index));
}

Result<bool> Statement::step() {
    if (bind_error_) return std::unexpected(*bind_error_);
    switch (sqlite3_step(stmt_)) {
        case SQLITE_ROW:  return true;
        case SQLITE_DONE: return false;
        default:          return sqlite_fail(sqlite3_db_handle(stmt_), "step");
    }
}

Result<> Statement::run() {
    while (true) {
        auto row = step();
        if (!row) return std::unexpected(row.error());
        if (!*row) return {};
    }
}

void Statement::reset() {
    // sqlite3_reset repeats the error of the last step, which was already reported
    sqlite3_reset(stmt_);
    sqlite3_clear_bindings(stmt_);
    bind_error_.reset();
}

bool Statement::is_null(int column) const {
    return sqlite3_column_type(stmt_, column) == SQLITE_NULL;
}

std::int64_t Statement::column_int64(int column) const {
    return sqlite3_column_int64(stmt_, column);
}

std::string Statement::column_text(int column) const {
    const auto* text = reinterpret_cast<const char*>(sqlite3_column_text(stmt_, column));
    if (text == nullptr) return {};
    return std::string(text, static_cast<std::size_t>(sqlite3_column_bytes(stmt_, column)));
}

std::optional<std::int64_t> Statement::column_optional_int64(int column) const {
    if (is_null(column)) return std::nullopt;
    return column_int64(column);
}

std::optional<std::string> Statement::column_optional_text(int column) const {
    if (is_null(column)) return std::nullopt;
    return column_text(column);
}

// == Database ===============================================================

Result<Database> Database::open(const std::filesystem::path& file) {
    if (auto created = create_private_file(file); !created) {
        return std::unexpected(created.error());
    }
    return open_with(file.string(), true);
}

Result<Database> Database::open_in_memory() {
    return open_with(":memory:", false);
}

Result<Database> Database::open_with(const std::string& name, bool file) {
    sqlite3* handle = nullptr;
    const int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX;
    const int code = sqlite3_open_v2(name.c_str(), &handle, flags, nullptr);
    // Even on failure there is usually a handle to report the error and close
    Database db(handle);
    if (code != SQLITE_OK) {
        if (handle == nullptr) return fail(ErrorKind::Storage, "open: out of memory");
        return sqlite_fail(handle, std::format("cannot open {}", name));
    }
    sqlite3_extended_result_codes(handle, 1);
    sqlite3_busy_timeout(handle, busy_timeout_ms);

    if (auto r = db.exec("PRAGMA foreign_keys = ON"); !r) return std::unexpected(r.error());
    if (file) {
        // Returns the mode in effect, which is not WAL e.g. on some network filesystems
        auto stmt = db.prepare("PRAGMA journal_mode = WAL");
        if (!stmt) return std::unexpected(stmt.error());
        auto row = stmt->step();
        if (!row) return std::unexpected(row.error());
        if (!*row || stmt->column_text(0) != "wal") {
            return fail(ErrorKind::Storage, std::format("cannot use WAL mode for {}", name));
        }
        stmt->reset();
        // In WAL mode NORMAL is safe: a crash can lose the last commits, not corrupt the file
        if (auto r = db.exec("PRAGMA synchronous = NORMAL"); !r) return std::unexpected(r.error());
    }
    return db;
}

Database::Database(Database&& other) noexcept : db_(std::exchange(other.db_, nullptr)) {}

Database& Database::operator=(Database&& other) noexcept {
    if (this != &other) {
        sqlite3_close_v2(db_);
        db_ = std::exchange(other.db_, nullptr);
    }
    return *this;
}

Database::~Database() {
    // close_v2 waits for statements that are still alive instead of failing
    if (sqlite3_close_v2(db_) != SQLITE_OK) {
        log::warn("sqlite: closing the database failed: {}", sqlite3_errmsg(db_));
    }
}

Result<> Database::exec(std::string_view sql) {
    // sqlite3_exec needs a NUL-terminated string
    const std::string text(sql);
    char* message = nullptr;
    const int code = sqlite3_exec(db_, text.c_str(), nullptr, nullptr, &message);
    if (code != SQLITE_OK) {
        std::string error = message != nullptr ? message : sqlite3_errstr(code);
        sqlite3_free(message);
        return fail(ErrorKind::Storage, std::format("exec: {}", error));
    }
    return {};
}

Result<Statement> Database::prepare(std::string_view sql) {
    sqlite3_stmt* stmt = nullptr;
    const char* tail = nullptr;
    const int code =
        sqlite3_prepare_v2(db_, sql.data(), static_cast<int>(sql.size()), &stmt, &tail);
    if (code != SQLITE_OK) {
        sqlite3_finalize(stmt);
        return sqlite_fail(db_, std::format("prepare \"{}\"", sql));
    }
    Statement result(stmt);
    if (stmt == nullptr) {
        return fail(ErrorKind::Storage, std::format("prepare \"{}\": no statement", sql));
    }
    const auto rest = sql.substr(static_cast<std::size_t>(tail - sql.data()));
    if (!is_blank(rest)) {
        return fail(ErrorKind::Storage,
                    std::format("prepare \"{}\": more than one statement", sql));
    }
    return result;
}

std::int64_t Database::changes() const {
    return sqlite3_changes64(db_);
}

bool Database::in_transaction() const {
    return sqlite3_get_autocommit(db_) == 0;
}

int Database::last_error_code() const {
    return sqlite3_extended_errcode(db_);
}

// == Transaction ============================================================

Result<Transaction> Transaction::begin(Database& db) {
    const bool savepoint = db.in_transaction();
    if (auto r = db.exec(savepoint ? "SAVEPOINT ec_tx" : "BEGIN IMMEDIATE"); !r) {
        return std::unexpected(r.error());
    }
    return Transaction(db, savepoint);
}

Transaction::Transaction(Transaction&& other) noexcept
    : db_(std::exchange(other.db_, nullptr)), savepoint_(other.savepoint_) {}

Transaction::~Transaction() {
    if (db_ != nullptr) rollback();
}

Result<> Transaction::commit() {
    if (db_ == nullptr) return fail(ErrorKind::Storage, "commit: the transaction is finished");
    if (auto r = db_->exec(savepoint_ ? "RELEASE ec_tx" : "COMMIT"); !r) {
        // Still open (e.g. SQLITE_BUSY); the destructor rolls it back
        return r;
    }
    db_ = nullptr;
    return {};
}

void Transaction::rollback() {
    // SQLite rolls the whole transaction back by itself after some errors
    // (e.g. a full disk); then there is nothing left to roll back
    if (!db_->in_transaction()) return;
    auto r = db_->exec(savepoint_ ? "ROLLBACK TO ec_tx; RELEASE ec_tx" : "ROLLBACK");
    if (!r) log::warn("sqlite: rollback failed: {}", r.error().message);
}

// == StatementCache =========================================================

Result<CachedStatement> StatementCache::get(std::string_view sql) {
    auto it = statements_.find(sql);
    if (it == statements_.end()) {
        auto stmt = db_->prepare(sql);
        if (!stmt) return std::unexpected(stmt.error());
        it = statements_.emplace(std::string(sql), std::move(*stmt)).first;
    }
    return CachedStatement(it->second);
}

}  // namespace ec::storage
