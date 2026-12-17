#pragma once
#include <memory>
#include <vector>
#include <filesystem>
#include "backend/mailbox.h"
#include <functional>
#include <optional>
#include <string>
#include "core/error.hpp"
#include "sync/progress.hpp"

class Application_frontend;
namespace ec::service {
class MailService;
}
/*
* Main application class, contains state information and allows for communication between backend and frontend.
*/
class Application {
public:
    enum class State {
        EMAIL_DRAFT,
        MENU,
        EMAIL_VIEW,
        LOG_IN,
        INVALID
    };
    void run(std::unique_ptr<Application_frontend> front);
    bool is_in_state(State state);
    void change_state(State new_state);
    void add_on_state_change_event(std::function<void(State, State)>);
    void set_current_email_address(std::string new_address);
    std::string get_current_email_address();
    // Returns false if the email could not be sent
    bool send_email(const MessageToSend& email);
    // What the UI shows after a sync of the current account
    struct SyncOutcome {
        std::optional<ec::Error> error;            // the sync failed; the cache is kept
        std::vector<std::string> skipped_folders;  // synced, but these folders were skipped
    };
    // Brings the cache of the current account up to date with the server.
    // Runs on the calling (UI) thread; `on_progress` is called as in
    // ec::sync::SyncOptions, e.g. to redraw a progress bar.
    SyncOutcome synchronize(const ec::sync::ProgressCallback& on_progress = {});
    // Reads the current account and its password again before the next
    // operation, e.g. after it was edited
    void reload_account();
    // Deletes the mail of this account saved on this computer (not on the
    // server); false (logged) if it failed
    bool remove_saved_mail(const std::string& email);
    std::vector<Folder> fetch_email_headers();
    EmailBodyData get_email_body(const std::string& uid, const std::string& folder_path);

    static std::filesystem::path get_config_home_path() noexcept;
    static std::filesystem::path get_data_home_path() noexcept;
    static std::string get_config_path() noexcept;

    Application();
    ~Application();
    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;
private:
    // The current account from config.json, with its password from the keyring
    Account get_current_account();
    Mailbox get_current_mailbox();
    // The mail cache with the current account in use, or why it cannot be used
    ec::Result<ec::service::MailService*> open_mail_service();
    // The same, with nullptr (logged) instead of the error
    ec::service::MailService* mail_service();
    std::unique_ptr<ec::service::MailService> mail_service_;
    // The address mail_service_ was last given, so the keyring is asked again
    // only when the account changes
    std::string mail_service_account_;
    State current_state;
    std::unique_ptr<Application_frontend> frontend;
    /*Email account the user is currently logged in and using.*/
    std::string current_email_address = "";
    std::vector<std::function<void(State, State)>> on_state_change_events{};
};
