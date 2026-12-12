#include "storage/account_store.hpp"

#include <format>
#include <sqlite3.h>
#include <utility>

namespace ec::storage {

namespace {

constexpr std::string_view select_columns = "SELECT id, email, password, imap_url, smtp_url";

Account read_account(const Statement& stmt) {
    return Account{
        .id = AccountId{stmt.column_int64(0)},
        .email = stmt.column_text(1),
        .password = stmt.column_text(2),
        .imap_url = stmt.column_text(3),
        .smtp_url = stmt.column_text(4),
    };
}

}  // namespace

Result<Account> AccountStore::add(Account account) {
    auto stmt = statements_.get(
        "INSERT INTO accounts (email, password, imap_url, smtp_url) VALUES (?, ?, ?, ?) "
        "RETURNING id");
    if (!stmt) return std::unexpected(stmt.error());
    (*stmt)
        ->bind(1, account.email)
        .bind(2, account.password)
        .bind(3, account.imap_url)
        .bind(4, account.smtp_url);
    auto row = (*stmt)->step();
    if (!row) {
        if (db_.last_error_code() == SQLITE_CONSTRAINT_UNIQUE) {
            return fail(ErrorKind::InvalidInput,
                        std::format("the account {} already exists", account.email));
        }
        return std::unexpected(row.error());
    }
    account.id = AccountId{(*stmt)->column_int64(0)};
    // RETURNING: the insert is complete only when the statement is done
    if (auto done = (*stmt)->run(); !done) return std::unexpected(done.error());
    return account;
}

Result<std::vector<Account>> AccountStore::list() {
    static const std::string sql = std::format("{} FROM accounts ORDER BY id", select_columns);
    auto stmt = statements_.get(sql);
    if (!stmt) return std::unexpected(stmt.error());
    std::vector<Account> accounts;
    while (true) {
        auto row = (*stmt)->step();
        if (!row) return std::unexpected(row.error());
        if (!*row) return accounts;
        accounts.push_back(read_account(**stmt));
    }
}

Result<Account> AccountStore::find(AccountId id) {
    static const std::string sql = std::format("{} FROM accounts WHERE id = ?", select_columns);
    auto stmt = statements_.get(sql);
    if (!stmt) return std::unexpected(stmt.error());
    (*stmt)->bind(1, id.value);
    auto row = (*stmt)->step();
    if (!row) return std::unexpected(row.error());
    if (!*row) return fail(ErrorKind::NotFound, std::format("no account with id {}", id.value));
    return read_account(**stmt);
}

Result<Account> AccountStore::find_by_email(std::string_view email) {
    static const std::string sql = std::format("{} FROM accounts WHERE email = ?", select_columns);
    auto stmt = statements_.get(sql);
    if (!stmt) return std::unexpected(stmt.error());
    (*stmt)->bind(1, email);
    auto row = (*stmt)->step();
    if (!row) return std::unexpected(row.error());
    if (!*row) return fail(ErrorKind::NotFound, std::format("no account {}", email));
    return read_account(**stmt);
}

Result<> AccountStore::update(const Account& account) {
    auto stmt = statements_.get(
        "UPDATE accounts SET email = ?, password = ?, imap_url = ?, smtp_url = ? WHERE id = ?");
    if (!stmt) return std::unexpected(stmt.error());
    (*stmt)
        ->bind(1, account.email)
        .bind(2, account.password)
        .bind(3, account.imap_url)
        .bind(4, account.smtp_url)
        .bind(5, account.id.value);
    if (auto r = (*stmt)->run(); !r) {
        if (db_.last_error_code() == SQLITE_CONSTRAINT_UNIQUE) {
            return fail(ErrorKind::InvalidInput,
                        std::format("another account is already {}", account.email));
        }
        return r;
    }
    if (db_.changes() == 0) {
        return fail(ErrorKind::NotFound, std::format("no account with id {}", account.id.value));
    }
    return {};
}

Result<> AccountStore::remove(AccountId id) {
    auto stmt = statements_.get("DELETE FROM accounts WHERE id = ?");
    if (!stmt) return std::unexpected(stmt.error());
    (*stmt)->bind(1, id.value);
    if (auto r = (*stmt)->run(); !r) return r;
    if (db_.changes() == 0) {
        return fail(ErrorKind::NotFound, std::format("no account with id {}", id.value));
    }
    return {};
}

}  // namespace ec::storage
