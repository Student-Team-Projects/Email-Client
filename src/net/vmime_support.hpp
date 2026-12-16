#pragma once

// VMime helpers private to the net module (not for its users: this header
// includes VMime).

#include <exception>
#include <string_view>
#include <vmime/vmime.hpp>

#include "core/env.hpp"
#include "core/error.hpp"

namespace ec::net::detail {

// Maps an exception thrown by VMime (or the standard library) to an Error.
// `doing` says what failed, e.g. "connecting to imap.example.com".
Error to_error(const std::exception& e, std::string_view doing);

// Makes the service verify the server's certificate against the system CAs
// (or SSL_CERT_FILE) and refuse to work without TLS. Tls error if no CA file
// can be read.
Result<> require_tls(const vmime::shared_ptr<vmime::net::service>& service, const EnvLookup& env);

}  // namespace ec::net::detail
