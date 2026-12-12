#pragma once

#include <expected>
#include <string>
#include <string_view>

namespace ec {

// What went wrong, coarse enough for the UI to decide how to react
// (e.g. ask for the password again on Auth, retry later on Network).
enum class ErrorKind {
    Network,
    Auth,
    Tls,
    Storage,
    Parse,
    NotFound,
    InvalidInput,
    Cancelled,
};

struct Error {
    ErrorKind kind;
    // For logs and the UI; must not contain passwords or message contents
    std::string message;

    bool operator==(const Error&) const = default;
};

// The public backend API reports failures through Result instead of throwing
template <class T = void>
using Result = std::expected<T, Error>;

// return fail(ErrorKind::NotFound, "no such folder");
std::unexpected<Error> fail(ErrorKind kind, std::string message);

std::string_view to_string(ErrorKind kind);

}  // namespace ec
