#pragma once

// Logging to a file, safe to call from any thread.
//
// Never logs to stderr: the TUI owns the terminal. Before init(), and with
// Level::Off, every call is a no-op (the message is not even formatted).
//
// Rule: never log passwords or message contents (bodies, HTML). Addresses,
// folder names, UIDs and error messages are fine.
//
//   ec::log::info("synced {} messages in {}", count, folder.value);

#include <filesystem>
#include <format>
#include <optional>
#include <string_view>
#include <utility>

#include "core/env.hpp"
#include "core/error.hpp"

namespace ec::log {

enum class Level { Debug, Info, Warn, Error, Off };

// The level used when EMAIL_CLIENT_LOG is not set
inline constexpr Level default_level = Level::Warn;

// "debug", "info", "warn", "error" or "off", case insensitive
std::optional<Level> parse_level(std::string_view text);

// Level from EMAIL_CLIENT_LOG; default_level if it is unset or invalid
Level level_from_environment(const EnvLookup& env = system_env);

// Starts appending messages at min_level and above to file (created if needed).
// Can be called again to switch to another file or level.
Result<> init(const std::filesystem::path& file, Level min_level);

// Closes the file; later calls are no-ops until the next init()
void shutdown();

namespace detail {
bool enabled(Level level);
void write(Level level, std::string_view message);

template <class... Args>
void log(Level level, std::format_string<Args...> fmt, Args&&... args) {
    if (enabled(level)) {
        write(level, std::format(fmt, std::forward<Args>(args)...));
    }
}
}  // namespace detail

template <class... Args>
void debug(std::format_string<Args...> fmt, Args&&... args) {
    detail::log(Level::Debug, fmt, std::forward<Args>(args)...);
}

template <class... Args>
void info(std::format_string<Args...> fmt, Args&&... args) {
    detail::log(Level::Info, fmt, std::forward<Args>(args)...);
}

template <class... Args>
void warn(std::format_string<Args...> fmt, Args&&... args) {
    detail::log(Level::Warn, fmt, std::forward<Args>(args)...);
}

template <class... Args>
void error(std::format_string<Args...> fmt, Args&&... args) {
    detail::log(Level::Error, fmt, std::forward<Args>(args)...);
}

}  // namespace ec::log
