#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace ec {

// Reads an environment variable; std::nullopt when it is not set.
// Code that depends on the environment takes one of these, so tests can pass a fake.
using EnvLookup = std::function<std::optional<std::string>(std::string_view)>;

// The real environment (std::getenv)
std::optional<std::string> system_env(std::string_view name);

}  // namespace ec
