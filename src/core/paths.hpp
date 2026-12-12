#pragma once

#include <filesystem>

#include "core/env.hpp"
#include "core/error.hpp"

namespace ec {

// Where the client keeps its files, following the XDG Base Directory spec.
struct Paths {
    std::filesystem::path config_dir;  // $XDG_CONFIG_HOME/email_client: settings
    std::filesystem::path data_dir;    // $XDG_DATA_HOME/email_client: accounts and the mail cache
    std::filesystem::path state_dir;   // $XDG_STATE_HOME/email_client: logs

    // Unset, empty or relative XDG variables fall back to the defaults under
    // $HOME (~/.config, ~/.local/share, ~/.local/state). Without HOME all three
    // are ./.email_client.
    static Paths from_environment(const EnvLookup& env = system_env);

    // Creates the directories that do not exist yet
    Result<> ensure_exist() const;
};

}  // namespace ec
