#include "core/env.hpp"

#include <cstdlib>

namespace ec {

std::optional<std::string> system_env(std::string_view name) {
    // std::getenv needs a null-terminated string
    const std::string key(name);
    if (const char* value = std::getenv(key.c_str())) {
        return std::string(value);
    }
    return std::nullopt;
}

}  // namespace ec
