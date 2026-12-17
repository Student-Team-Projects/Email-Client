#pragma once

#include <string>

namespace credential_store {
void store(const std::string& username, const std::string& imap_host,
           const std::string& password);
std::string lookup(const std::string& username, const std::string& imap_host);
// Removes the password, if there is one
void remove(const std::string& username, const std::string& imap_host);
}