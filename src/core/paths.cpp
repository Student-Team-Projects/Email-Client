#include "core/paths.hpp"

#include <format>
#include <optional>
#include <string_view>
#include <system_error>

namespace ec {

namespace {

constexpr std::string_view app_dir_name = "email_client";

// The XDG spec says to ignore empty and relative values
std::optional<std::filesystem::path> xdg_dir(const EnvLookup& env, std::string_view name) {
    auto value = env(name);
    if (!value || value->empty()) {
        return std::nullopt;
    }
    std::filesystem::path path(*value);
    if (!path.is_absolute()) {
        return std::nullopt;
    }
    return path;
}

std::filesystem::path resolve(const EnvLookup& env, std::string_view xdg_name,
                              const std::optional<std::filesystem::path>& home,
                              std::string_view home_relative) {
    if (auto dir = xdg_dir(env, xdg_name)) {
        return *dir / app_dir_name;
    }
    if (home) {
        return *home / home_relative / app_dir_name;
    }
    return std::filesystem::current_path() / ".email_client";
}

}  // namespace

Paths Paths::from_environment(const EnvLookup& env) {
    std::optional<std::filesystem::path> home;
    if (auto value = env("HOME"); value && !value->empty()) {
        home = std::filesystem::path(*value);
    }
    return Paths{
        .config_dir = resolve(env, "XDG_CONFIG_HOME", home, ".config"),
        .data_dir = resolve(env, "XDG_DATA_HOME", home, ".local/share"),
        .state_dir = resolve(env, "XDG_STATE_HOME", home, ".local/state"),
    };
}

Result<> Paths::ensure_exist() const {
    for (const auto* dir : {&config_dir, &data_dir, &state_dir}) {
        std::error_code error;
        std::filesystem::create_directories(*dir, error);
        if (error) {
            return fail(ErrorKind::Storage,
                        std::format("cannot create {}: {}", dir->string(), error.message()));
        }
    }
    return {};
}

}  // namespace ec
