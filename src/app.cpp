#include "app.hpp"
#include "frontend/app_frontend.hpp"
#include "backend/mail_types.h"
#include "backend/mailbox.h"
#include "backend/credential_store.h"
#include "backend/html_parser.h"
#include "core/paths.hpp"
#include "logging/log.hpp"
#include "service/mail_service.hpp"
#include <memory>
#include <algorithm>
#include <charconv>

#include <iostream>
#include <fstream>

#include <nlohmann/json.hpp>
#include "logging/logging.hpp"

namespace{

    void setup_config_file(){
        logging::log("setup_config_file");
        std::filesystem::create_directories(Application::get_config_home_path());
        std::filesystem::create_directories(Application::get_data_home_path());

        bool needs_init = !std::filesystem::exists(Application::get_config_path());

        if(needs_init){
            std::ofstream config_file_new(Application::get_config_path());
            config_file_new << "[]" << std::endl;
            config_file_new.close();
        }

        const auto config_path = Application::get_config_path();
        std::error_code permission_error;
        std::filesystem::permissions(config_path,
            std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
            std::filesystem::perm_options::replace, permission_error);
        if (permission_error) {
            throw std::runtime_error("Could not secure account configuration: " +
                                     permission_error.message());
        }

        std::ifstream config_file(config_path);
        nlohmann::json config;
        config_file >> config;

        bool migrated = false;
        for (auto& account : config) {
            if (!account.is_object()) continue;
            const auto password = account.find("password");
            if (password == account.end()) continue;

            const auto username = account.at("username").get<std::string>();
            const auto imap_host = account.at("imapHost").get<std::string>();
            credential_store::store(username, imap_host,
                                     password->get<std::string>());
            account.erase("password");
            migrated = true;
        }

        if (migrated) {
            auto temporary_path = config_path;
            temporary_path += ".tmp";
            std::ofstream updated_config(temporary_path, std::ios::trunc);
            if (!updated_config) {
                throw std::runtime_error("Could not create updated account configuration");
            }
            updated_config << config.dump(2) << std::endl;
            updated_config.close();
            if (!updated_config) {
                throw std::runtime_error("Could not write updated account configuration");
            }

            std::filesystem::permissions(temporary_path,
                std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
                std::filesystem::perm_options::replace, permission_error);
            if (permission_error) {
                throw std::runtime_error("Could not secure updated account configuration: " +
                                         permission_error.message());
            }
            std::filesystem::rename(temporary_path, config_path);
        }
    }
}

void Application::run(std::unique_ptr<Application_frontend> front){
    logging::log("app_run");
    frontend = std::move(front);
    frontend->run();
    if(frontend->loginSucceeded == false) return;
}

bool Application::is_in_state(State state){
    logging::log("app_is_in_state");
    return state == current_state;
}

void Application::change_state(State new_state){
    logging::log("app_change_state");
    auto old_state = current_state;
    current_state = new_state;

    for(auto on_event : on_state_change_events){
        on_event(old_state, new_state);
    }
}

void Application::add_on_state_change_event(std::function<void(State, State)> on_event){
    logging::log("app_on_state_change_event");
    on_state_change_events.push_back(on_event);
}

/*
* Use this method if you want to send an email from currently selected email address.
*/
bool Application::send_email(const MessageToSend& email){
    logging::log("app_send_email");
    if(email.recipient.empty() || email.subject.empty() || email.body.empty()){
        return false;
    }

    try {
        Mailbox mailbox = get_current_mailbox();
        if(!mailbox.send(email)){
            return false;
        }
    } catch (const std::exception& e) {
        logging::log(std::string("Error sending email: ") + e.what());
        return false;
    }
    logging::log("email sent");
    return true;
}

Application::SyncOutcome Application::synchronize(const ec::sync::ProgressCallback& on_progress)
{
    logging::log("app_synchronize");
    SyncOutcome outcome;
    auto mail = open_mail_service();
    if (!mail) {
        outcome.error = mail.error();
        return outcome;
    }
    auto report = (*mail)->sync({}, on_progress);
    if (!report) {
        ec::log::error("app: sync failed: {}", report.error().message);
        // Read the account and its password again next time: they may have
        // been corrected by then (e.g. the new account form tried again)
        mail_service_account_.clear();
        outcome.error = report.error();
        return outcome;
    }
    for (const auto& failure : report->failed) {
        outcome.skipped_folders.push_back(failure.path.value);
    }
    return outcome;
}

std::vector<Folder> Application::fetch_email_headers(){
    logging::log("app_fetch_email_headers");
    std::vector<Folder> result;
    auto* mail = mail_service();
    if (mail == nullptr) return result;

    auto folders = mail->folders();
    if (!folders) {
        ec::log::error("app: cannot read the folders: {}", folders.error().message);
        return result;
    }
    // The cache in the types the UI uses: the inbox first, newest messages first
    for (const auto& folder : *folders) {
        Folder ui_folder{folder.path.value, {}};
        auto headers = mail->headers(folder.id);
        if (!headers) {
            ec::log::error("app: cannot read the messages in {}: {}", folder.path.value,
                           headers.error().message);
            continue;
        }
        for (const auto& header : *headers) {
            std::string recipients;
            for (const auto& address : header.to) {
                if (!recipients.empty()) recipients += ", ";
                recipients += address;
            }
            ui_folder.messages.push_back(MessageHeader{recipients, header.from, header.subject,
                                                       std::to_string(header.uid.value),
                                                       folder.path.value});
        }
        result.push_back(std::move(ui_folder));
    }
    return result;
}

EmailBodyData Application::get_email_body(const std::string &uid, const std::string &folder_path)
{
    logging::log("app_get_email_body");
    // Shown in place of the message, so the user sees why it is missing
    const auto notice = [](const std::string& text) {
        return EmailBodyData{HtmlParser::plain_text_to_styled_lines(text)};
    };

    auto* mail = mail_service();
    if (mail == nullptr) return notice("The mail cache could not be opened; see the log.");

    std::uint32_t uid_value = 0;
    const auto [end, error] = std::from_chars(uid.data(), uid.data() + uid.size(), uid_value);
    if (error != std::errc{} || end != uid.data() + uid.size()) return {};

    auto header = mail->find_message(ec::FolderPath{folder_path}, ec::Uid{uid_value});
    if (!header || !*header) {
        return notice("This message is no longer in the cache.");
    }
    auto body = mail->body(**header);
    if (!body) {
        ec::log::warn("app: cannot load message {} in {}: {}", uid, folder_path,
                      body.error().message);
        return notice("Could not load this message: " + body.error().message);
    }

    // The cache keeps the raw text; it is parsed for display each time
    EmailBodyData result;
    result.htmlLines = body->html ? HtmlParser::extract_styled_lines(*body->html)
                                  : HtmlParser::plain_text_to_styled_lines(body->text);
    return result;
}

std::filesystem::path Application::get_config_home_path() noexcept
{
    logging::log("app_get_config_home_path");
    const char* config_home = std::getenv("XDG_CONFIG_HOME");
    if (config_home != nullptr) return std::filesystem::path(config_home) / "email_client";
    const char* home = std::getenv("HOME");
    if (home != nullptr) return std::filesystem::path(home) / ".config" / "email_client";
    return std::filesystem::current_path() / ".email_client";
}

std::filesystem::path Application::get_data_home_path() noexcept
{
    logging::log("app_get_data_home_path");
    const char* data_home = std::getenv("XDG_DATA_HOME");
    if (data_home != nullptr) return std::filesystem::path(data_home) / "email_client";
    const char* home = std::getenv("HOME");
    if (home != nullptr) return std::filesystem::path(home) / ".local" / "share" / "email_client";
    return std::filesystem::current_path() / ".email_client";
}

std::string Application::get_config_path() noexcept
{
    logging::log("app_get_config_path");
    return Application::get_config_home_path() / "config.json";
}

void Application::set_current_email_address(std::string new_address){
    logging::log("app_set_current_email_address: "+new_address);
    current_email_address = new_address;
    logging::log("set_current");
    // Refresh emails immidiately if we have some loaded
    frontend->refresh_emails();
    logging::log("after_refresh");
    // Downloading them is up to the caller (synchronize), so the UI can show
    // the progress and what went wrong
}

std::string Application::get_current_email_address(){
    logging::log("app_get_current_email_address");
    return current_email_address;
}

Application::Application()
:   current_state(State::INVALID)
{
    setup_config_file();
    change_state(State::LOG_IN);
}

Application::~Application() = default;

Account Application::get_current_account()
{
    logging::log("app_get_current_account");
    std::ifstream configFile(get_config_path());
    if (!configFile){
        logging::log("Failed to open config.json");
    }

    nlohmann::json config;
    configFile >> config;

    Account account;
    account.username = current_email_address;

    auto user = std::find_if(config.begin(), config.end(), [&](const auto& v){
        return v["username"] == account.username;
    });
    if(user == config.end()) {
        // We have to handle this more gracefully
        throw std::runtime_error("No app password provided for the current email address!");
    }
    account.smtpHost = (*user)["smtpHost"];
    account.imapHost = (*user)["imapHost"];
    account.password = credential_store::lookup(account.username, account.imapHost);
    return account;
}

Mailbox Application::get_current_mailbox()
{
    logging::log("app_get_current_mailbox");
    return Mailbox(get_current_account());
}

void Application::reload_account()
{
    mail_service_account_.clear();
}

bool Application::remove_saved_mail(const std::string& email)
{
    if (!mail_service_) {
        auto opened = ec::service::MailService::open(ec::Paths::from_environment());
        if (!opened) {
            ec::log::error("app: cannot open the mail database: {}", opened.error().message);
            return false;
        }
        mail_service_ = std::move(*opened);
        mail_service_account_.clear();
    }
    if (auto removed = mail_service_->remove_account(email); !removed) {
        ec::log::error("app: cannot remove the mail of {}: {}", email, removed.error().message);
        return false;
    }
    if (mail_service_account_ == email) mail_service_account_.clear();
    return true;
}

ec::service::MailService* Application::mail_service()
{
    auto mail = open_mail_service();
    return mail ? *mail : nullptr;
}

ec::Result<ec::service::MailService*> Application::open_mail_service()
{
    if (!mail_service_) {
        auto opened = ec::service::MailService::open(ec::Paths::from_environment());
        if (!opened) {
            ec::log::error("app: cannot open the mail database: {}", opened.error().message);
            return std::unexpected(opened.error());
        }
        mail_service_ = std::move(*opened);
        mail_service_account_.clear();
    }

    if (mail_service_account_ != current_email_address) {
        Account account;
        try {
            account = get_current_account();
        } catch (const std::exception& e) {
            // Missing from config.json, or its password not in the keyring
            ec::log::error("app: no usable account {}: {}", current_email_address, e.what());
            return ec::fail(ec::ErrorKind::NotFound, e.what());
        }
        const ec::Account current{.id = {},
                                  .email = account.username,
                                  .password = account.password,
                                  .imap_url = account.imapHost,
                                  .smtp_url = account.smtpHost};
        if (auto id = mail_service_->use_account(current); !id) {
            ec::log::error("app: cannot use the account {}: {}", account.username,
                           id.error().message);
            return std::unexpected(id.error());
        }
        mail_service_account_ = current_email_address;
    }
    return mail_service_.get();
}
