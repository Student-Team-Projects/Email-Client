#include "logging/log.hpp"

#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>

namespace ec::log {

namespace {

// A log bigger than this is moved to <file>.old at init(), so it cannot grow forever
constexpr std::uintmax_t max_size_at_init = 4 * 1024 * 1024;

// Checked without the mutex, so disabled levels cost one atomic load
std::atomic<Level> min_level{Level::Off};

std::mutex mutex;
std::FILE* file = nullptr;  // guarded by mutex

std::string_view level_name(Level level) {
    switch (level) {
        case Level::Debug: return "DEBUG";
        case Level::Info:  return "INFO ";
        case Level::Warn:  return "WARN ";
        case Level::Error: return "ERROR";
        case Level::Off:   break;
    }
    return "?????";
}

const std::string& thread_id() {
    // std::formatter<std::thread::id> is missing in GCC 13
    thread_local const std::string id = [] {
        std::ostringstream out;
        out << std::this_thread::get_id();
        return out.str();
    }();
    return id;
}

// One message is always one line, so the log can be read with grep
void append_escaped(std::string& out, std::string_view message) {
    for (char c : message) {
        switch (c) {
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            default:   out += c;
        }
    }
}

void close_file() {
    if (file != nullptr) {
        std::fclose(file);
        file = nullptr;
    }
}

}  // namespace

std::optional<Level> parse_level(std::string_view text) {
    std::string lower;
    for (char c : text) {
        lower += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    if (lower == "debug") return Level::Debug;
    if (lower == "info") return Level::Info;
    if (lower == "warn" || lower == "warning") return Level::Warn;
    if (lower == "error") return Level::Error;
    if (lower == "off") return Level::Off;
    return std::nullopt;
}

Level level_from_environment(const EnvLookup& env) {
    if (auto value = env("EMAIL_CLIENT_LOG")) {
        if (auto level = parse_level(*value)) {
            return *level;
        }
    }
    return default_level;
}

Result<> init(const std::filesystem::path& path, Level level) {
    std::lock_guard lock(mutex);
    min_level = Level::Off;
    close_file();
    if (level == Level::Off) {
        return {};
    }

    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    if (!error && size > max_size_at_init) {
        auto old = path;
        old += ".old";
        std::filesystem::rename(path, old, error);  // best effort
    }

    file = std::fopen(path.c_str(), "a");
    if (file == nullptr) {
        return fail(ErrorKind::Storage, std::format("cannot open log file {}", path.string()));
    }
    min_level = level;
    return {};
}

void shutdown() {
    std::lock_guard lock(mutex);
    min_level = Level::Off;
    close_file();
}

namespace detail {

bool enabled(Level level) {
    const Level min = min_level.load(std::memory_order_relaxed);
    return min != Level::Off && level != Level::Off && level >= min;
}

void write(Level level, std::string_view message) {
    const auto now =
        std::chrono::floor<std::chrono::milliseconds>(std::chrono::system_clock::now());
    // 2026-01-31T12:34:56.789Z WARN  [140234567890] message
    std::string line = std::format("{:%FT%T}Z {} [{}] ", now, level_name(level), thread_id());
    append_escaped(line, message);
    line += '\n';

    std::lock_guard lock(mutex);
    if (file == nullptr) {
        return;
    }
    std::fwrite(line.data(), 1, line.size(), file);
    // Flushed on every line, so nothing is lost when the client crashes
    std::fflush(file);
}

}  // namespace detail

}  // namespace ec::log
