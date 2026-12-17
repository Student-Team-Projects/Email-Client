#include "account_config.hpp"

#include <filesystem>
#include <fstream>
#include <functional>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include "app.hpp"
#include "logging/logging.hpp"

namespace account_config {
namespace {

nlohmann::json read() {
    std::ifstream file(Application::get_config_path());
    if (!file) throw std::runtime_error("cannot open config.json");
    nlohmann::json config;
    file >> config;
    if (!config.is_array()) throw std::runtime_error("config.json is not a list of accounts");
    return config;
}

void write(const nlohmann::json& config) {
    const std::string path = Application::get_config_path();
    std::ofstream file(path, std::ios::trunc);
    file << config;
    file.close();
    if (!file) throw std::runtime_error("cannot write config.json");
    std::filesystem::permissions(path,
        std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
        std::filesystem::perm_options::replace);
}

bool isAccount(const nlohmann::json& entry, const std::string& username) {
    return entry.is_object() && entry.value("username", "") == username;
}

// Reads config.json, lets `change` edit it and writes it back
bool modify(const char* what, const std::function<void(nlohmann::json&)>& change) {
    try {
        auto config = read();
        change(config);
        write(config);
        return true;
    } catch (const std::exception& e) {
        logging::log(std::string("Failed to ") + what + " in config.json: " + e.what());
        return false;
    }
}

}  // namespace

std::optional<Account> find(const std::string& username) {
    try {
        for (const auto& entry : read()) {
            if (!isAccount(entry, username)) continue;
            Account account;
            account.username = username;
            account.smtpHost = entry.value("smtpHost", "");
            account.imapHost = entry.value("imapHost", "");
            return account;
        }
    } catch (const std::exception& e) {
        logging::log(std::string("Failed to read config.json: ") + e.what());
    }
    return std::nullopt;
}

bool update_servers(const std::string& username, const std::string& smtpHost,
                    const std::string& imapHost) {
    return modify("update the account", [&](nlohmann::json& config) {
        for (auto& entry : config) {
            if (!isAccount(entry, username)) continue;
            entry["smtpHost"] = smtpHost;
            entry["imapHost"] = imapHost;
            return;
        }
        throw std::runtime_error("no account " + username);
    });
}

bool remove(const std::string& username) {
    return modify("remove the account", [&](nlohmann::json& config) {
        nlohmann::json kept = nlohmann::json::array();
        for (const auto& entry : config) {
            if (!isAccount(entry, username)) kept.push_back(entry);
        }
        config = std::move(kept);
    });
}

}  // namespace account_config
