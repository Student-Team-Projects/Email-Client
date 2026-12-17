#pragma once

// Changes to the accounts in config.json. It holds the address and the
// servers of each account; the passwords are in the system keyring.

#include <optional>
#include <string>

#include "backend/account.h"

namespace account_config {

// The account with this address, without its password; nothing if there is
// none or config.json cannot be read (logged)
std::optional<Account> find(const std::string& username);

// Sets the servers of the account `username`; false (logged) on failure
bool update_servers(const std::string& username, const std::string& smtpHost,
                    const std::string& imapHost);

// Removes the account `username`; false (logged) on failure
bool remove(const std::string& username);

}  // namespace account_config
