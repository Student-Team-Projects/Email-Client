#pragma once

#include <string_view>
#include <vector>

#include "core/error.hpp"
#include "core/types.hpp"
#include "storage/sqlite.hpp"

namespace ec::storage {

// The accounts table of the mail database. Same threading rules as Database:
// one thread only.
//
// Passwords are not stored: they are kept in the system keyring. add() and
// update() ignore Account::password, and the accounts read back have an
// empty one.
class AccountStore {
public:
    explicit AccountStore(Database& db) : db_(db), statements_(db) {}

    // The database assigns the id (account.id is ignored). An account with the
    // same e-mail (ignoring case) already exists: InvalidInput.
    Result<Account> add(Account account);

    // Ordered by id, i.e. as they were added
    Result<std::vector<Account>> list();

    // NotFound if there is no such account
    Result<Account> find(AccountId id);
    Result<Account> find_by_email(std::string_view email);  // ignoring case

    // Updates every field but the id (and the password, which is not stored).
    // NotFound, or InvalidInput if the new
    // e-mail belongs to another account.
    Result<> update(const Account& account);

    // Also deletes the account's folders, messages and bodies. NotFound if
    // there is no such account.
    Result<> remove(AccountId id);

private:
    Database& db_;
    StatementCache statements_;
};

}  // namespace ec::storage
