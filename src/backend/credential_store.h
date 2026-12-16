#pragma once

#include <string>

namespace credential_store {
void store(const std::string& username, const std::string& imap_host,
           const std::string& password);
std::string lookup(const std::string& username, const std::string& imap_host);
}