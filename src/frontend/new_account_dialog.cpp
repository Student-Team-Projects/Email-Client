#include "new_account_dialog.hpp"
#include "app_theme.hpp"
#include "account_helper.hpp"
#include "backend/credential_store.h"
#include "sync_progress.hpp"
#include "account_config.hpp"
#include <filesystem>

namespace {
    // One length limit for every field; hosts and app passwords can be long
    constexpr int fieldMaxLen = 256;
}

NewAccountDialog::NewAccountDialog(TRect r, Application& app, const Account* editing) :
    TWindowInit(&TDialog::initFrame),
    TDialog(r, editing ? "Edit account" : "Create new account"),
    app(app) {
    if (editing) original = *editing;
    options |= ofCentered;

    int labelW = 11;   // fits the longest label, "SMTP Host:"
    int inputW = 40;
    int gap = 1;
    int formTotalWidth = labelW + gap + inputW;
    int formStartX = (size.x - formTotalWidth) / 2;
    if (formStartX < 1) formStartX = 1;
    int inputX = formStartX + labelW + gap;

    int wCreate = 12;
    int wLogin = 17;
    int btnGap = 2;
    int rowBtnWidth = wCreate + btnGap + wLogin;
    int rowBtnX = (size.x - rowBtnWidth) / 2;

    int groupHeight = 10;  // 4 fields every 2 rows + buttons

    int availableHeight = size.y - 3;
    int y = (availableHeight - groupHeight) / 2;

    if (y < 1) y = 1;

    auto addField = [&](const char* label, TInputLine* input) {
        insert(new TLabel(TRect(formStartX, y, formStartX + labelW, y + 1), label, input));
        insert(input);
        y += 2;
    };

    user = new TInputLine(TRect(inputX, y, inputX + inputW, y + 1), fieldMaxLen);
    addField("~U~ser:", user);

    pass = new TPasswordInputLine(TRect(inputX, y, inputX + inputW, y + 1), fieldMaxLen);
    addField("~P~ass:", pass);
    if (original) {
        insert(new TStaticText(TRect(inputX, y - 1, inputX + inputW, y),
                               "Leave empty to keep the password"));
    }

    smtpHost = new TInputLine(TRect(inputX, y, inputX + inputW, y + 1), fieldMaxLen);
    strnzcpy(smtpHost->data, "smtps://smtp.gmail.com:465", fieldMaxLen);
    addField("~S~MTP Host:", smtpHost);

    imapHost = new TInputLine(TRect(inputX, y, inputX + inputW, y + 1), fieldMaxLen);
    strnzcpy(imapHost->data, "imaps://imap.gmail.com:993", fieldMaxLen);
    addField("~I~MAP Host:", imapHost);

    insert(new TButton(TRect(rowBtnX, y, rowBtnX + wCreate, y + 2),
                       original ? "Sa~v~e" : "~C~reate", cmOK, bfDefault));

    rowBtnX += wCreate + btnGap;

    insert(new TButton(TRect(rowBtnX, y, rowBtnX + wLogin, y + 2),
                       "Cancel", cmLogin, bfNormal));

    int wExit = 10;
    int exitX = (size.x - wExit) / 2;
    int bottomY = size.y - 3; // 3 linie od dołu

    insert(new TButton(TRect(exitX, bottomY, exitX + wExit, bottomY + 2),
                       "Exit", cmCancel, bfNormal));

    if (original) {
        // The address identifies the account, so it stays as it is
        strnzcpy(user->data, original->username, fieldMaxLen);
        user->options &= ~ofSelectable;
        strnzcpy(smtpHost->data, original->smtpHost, fieldMaxLen);
        strnzcpy(imapHost->data, original->imapHost, fieldMaxLen);
        pass->select();
        return;
    }

    // Start typing in the first field instead of having "Exit" focused
    user->select();
}


Account NewAccountDialog::account() const {
    Account account;
    account.username = user->data;
    account.password = pass->data;
    account.smtpHost = smtpHost->data;
    account.imapHost = imapHost->data;
    return account;
}

void NewAccountDialog::handleEvent(TEvent& event){
    if (event.what == evCommand && event.message.command == cmLogin){
        endModal(cmLogin);
        clearEvent(event);
        return;
    }
    // "Save" in edit mode goes back to the account list, it does not log in
    if (original && event.what == evCommand && event.message.command == cmOK){
        clearEvent(event);
        if (save_changes()) endModal(cmLogin);
        return;
    }

    TDialog::handleEvent(event);
}

// "Create" ends the dialog only after the form is valid and the account is saved
Boolean NewAccountDialog::valid(ushort command){
    if(!TDialog::valid(command)){
        return false;
    }
    if(command != cmOK){
        return true;
    }

    Account new_account = account();
    if(!validate(new_account) || !add_account(new_account)){
        return false;
    }

    try {
        app.set_current_email_address(new_account.username);
    } catch (const std::exception& e) {
        logging::log(std::string("Login failed: ") + e.what());
        remove_account(new_account);
        messageBox(std::string("Could not log in:\n") + e.what(), mfError | mfOKButton);
        return false;
    }

    // The account is kept only if it works, so a mistyped password or host
    // can be corrected here and "Create" pressed again
    const auto outcome = syncWithProgress(app, new_account.username);
    if (outcome.error) {
        remove_account(new_account);
        showSyncMessage(syncErrorText(*outcome.error, new_account.username) +
                            "\n\nThe account was not added. Correct it and press Create again.",
                        true);
        return false;
    }
    showSkippedFolders(outcome.skipped_folders);
    return true;
}

void NewAccountDialog::remove_account(const Account& account){
    try {
        credential_store::remove(account.username, account.imapHost);
    } catch (const std::exception& e) {
        logging::log(std::string("Failed to remove account password: ") + e.what());
    }

    account_config::remove(account.username);
}

bool NewAccountDialog::save_changes(){
    Account changed = account();
    changed.username = original->username;
    if (!validate(changed, false)) return false;

    // The keyring keeps the password under the address and the IMAP server,
    // so a new IMAP server needs the password moved there
    const bool newImapHost = changed.imapHost != original->imapHost;
    try {
        std::string password = changed.password;
        if (password.empty() && newImapHost) {
            password = credential_store::lookup(original->username, original->imapHost);
        }
        if (!password.empty()) {
            credential_store::store(changed.username, changed.imapHost, password);
        }
        if (newImapHost) {
            credential_store::remove(original->username, original->imapHost);
        }
    } catch (const std::exception& e) {
        logging::log(std::string("Failed to save account password: ") + e.what());
        showSyncMessage(std::string("Could not save the password in the system keyring:\n") +
                            e.what(),
                        true);
        return false;
    }

    if (!account_config::update_servers(changed.username, changed.smtpHost, changed.imapHost)) {
        messageBox("Could not save config.json.", mfError | mfOKButton);
        return false;
    }
    // Use the new password and servers from the next login on
    app.reload_account();
    return true;
}

bool NewAccountDialog::validate(const Account& account, bool passwordRequired){
    auto fail = [](const char* msg) {
        messageBox(msg, mfError | mfOKButton);
        return false;
    };

    if(account.username.empty() || (passwordRequired && account.password.empty())
       || account.smtpHost.empty() || account.imapHost.empty()){
        return fail("All fields are required.");
    }
    if(account.username.find('@') == std::string::npos){
        return fail("User must be an email address, e.g. alice@example.com.");
    }
    if(account.smtpHost.find("://") == std::string::npos){
        return fail("SMTP host must be a URL, e.g. smtps://smtp.gmail.com:465.");
    }
    if(account.imapHost.find("://") == std::string::npos){
        return fail("IMAP host must be a URL, e.g. imaps://imap.gmail.com:993.");
    }
    return true;
}

bool NewAccountDialog::add_account(const Account& new_account){
    const std::string path = Application::get_config_path();

    nlohmann::json config = nlohmann::json::array();
    try {
        std::ifstream configFile(path);
        if (configFile){
            configFile >> config;
        }
    } catch (const std::exception& e) {
        logging::log(std::string("Failed to read config.json: ") + e.what());
        messageBox("config.json is damaged, the account was not saved.", mfError | mfOKButton);
        return false;
    }

    for (const auto& existing : config) {
        if (existing.value("username", "") == new_account.username) {
            messageBox("This account already exists.", mfError | mfOKButton);
            return false;
        }
    }

    try {
        credential_store::store(new_account.username, new_account.imapHost,
                                new_account.password);
    } catch (const std::exception& e) {
        logging::log(std::string("Failed to save account password: ") + e.what());
        messageBox("Could not save the account password to the system keyring.",
                   mfError | mfOKButton);
        return false;
    }

    config.push_back(accountToJson(new_account));

    std::ofstream new_config_file(path, std::ios::trunc);
    new_config_file << config;
    new_config_file.close();
    if (!new_config_file) {
        logging::log("Failed to write config.json");
        messageBox("Could not save config.json.", mfError | mfOKButton);
        return false;
    }

    // Keep account configuration private to the current user.
    std::error_code ec;
    std::filesystem::permissions(path,
        std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
        std::filesystem::perm_options::replace, ec);
    if (ec) {
        logging::log("Failed to set config.json permissions: " + ec.message());
    }
    return true;
}

TColorAttr NewAccountDialog::mapColor(uchar index) noexcept {
    TColorAttr defaultColor = TDialog::mapColor(index);
    return AppTheme::getColor(index, defaultColor);
}
