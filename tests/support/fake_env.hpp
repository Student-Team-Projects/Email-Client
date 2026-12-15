#pragma once

#include <map>
#include <string>

#include "core/env.hpp"

namespace ec::test {

// An EnvLookup that sees only the given variables
inline EnvLookup fake_env(std::map<std::string, std::string, std::less<>> vars) {
    return [vars = std::move(vars)](std::string_view name) -> std::optional<std::string> {
        if (auto it = vars.find(name); it != vars.end()) {
            return it->second;
        }
        return std::nullopt;
    };
}

}  // namespace ec::test
