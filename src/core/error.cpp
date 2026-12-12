#include "core/error.hpp"

#include <utility>

namespace ec {

std::unexpected<Error> fail(ErrorKind kind, std::string message) {
    return std::unexpected(Error{kind, std::move(message)});
}

std::string_view to_string(ErrorKind kind) {
    switch (kind) {
        case ErrorKind::Network:      return "network";
        case ErrorKind::Auth:         return "auth";
        case ErrorKind::Tls:          return "tls";
        case ErrorKind::Storage:      return "storage";
        case ErrorKind::Parse:        return "parse";
        case ErrorKind::NotFound:     return "not found";
        case ErrorKind::InvalidInput: return "invalid input";
        case ErrorKind::Cancelled:    return "cancelled";
    }
    return "unknown";
}

}  // namespace ec
