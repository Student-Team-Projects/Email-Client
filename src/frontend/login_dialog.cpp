#include "login_dialog.hpp"
#include "app_theme.hpp"
#include "account_helper.hpp"
#include "sync_progress.hpp"
#include "account_config.hpp"
#include "backend/credential_store.h"

LoginDialog::LoginDialog(TRect r, Application& app) :
    TWindowInit(&TDialog::initFrame),
    TDialog(r, "Login"),
    app(app) {
    options |= ofCentered;

    int marginX = 2;
    int topY = 2;
    int bottomY = size.y - 4;

    insert(new TLabel(TRect(marginX, 1, size.x, 2), "Choose account:", this));

    TRect scrollRect(size.x - marginX - 1, topY, size.x - marginX, bottomY);
    TScrollBar* listScroll = new TScrollBar(scrollRect);
    insert(listScroll);

    TRect listRect(marginX, topY, size.x - marginX - 1, bottomY);
    list = new TListBox(listRect, 1, listScroll);
    reloadAccounts();
    insert(list);

    struct ButtonSpec {
        const char* title;
        ushort command;
        int width;
        ushort flags;
    };
    const ButtonSpec buttons[] = {
        {"~C~hoose", cmOK, 12, bfDefault},
        {"~N~ew account", cmNewAccount, 16, bfNormal},
        {"~E~dit", cmEditAccount, 10, bfNormal},
        {"~D~elete", cmDeleteAccount, 12, bfNormal},
        {"Exit", cmCancel, 12, bfNormal},
    };
    const int btnY = size.y - 3;
    const int btnGap = 2;
    int totalBtnWidth = -btnGap;
    for (const auto& button : buttons) totalBtnWidth += button.width + btnGap;

    int startX = (size.x - totalBtnWidth) / 2;
    for (const auto& button : buttons) {
        insert(new TButton(TRect(startX, btnY, startX + button.width, btnY + 2),
                           button.title, button.command, button.flags));
        startX += button.width + btnGap;
    }

    // Start with the account list focused. Otherwise the last inserted view
    // ("Exit") has the focus and pressing Enter closes the application.
    list->select();
}

std::string LoginDialog::username() const {
    if(list == nullptr || list->range == 0 || list->focused < 0 || list->focused >= list->range){
        return "";
    }
    // TListBox::getText() writes the terminating '\0' at dest[maxLen],
    // so pass one less than the buffer size
    char user[256];
    list->getText(user, list->focused, sizeof(user) - 1);
    return std::string(user);
}

void LoginDialog::handleEvent(TEvent& event){
    if (event.what == evCommand){
        if(event.message.command == cmNewAccount) {
            endModal(cmNewAccount);
        }
        if(event.message.command == cmEditAccount) {
            clearEvent(event);
            editTarget = username();
            if (editTarget.empty()) {
                messageBox("No account selected.", mfInformation | mfOKButton);
            } else {
                endModal(cmEditAccount);
            }
            return;
        }
        if(event.message.command == cmDeleteAccount) {
            clearEvent(event);
            deleteSelected();
            return;
        }
    }

    TDialog::handleEvent(event);

    // Double click or Space on an account works like "Choose"
    // (Enter already does, through the default button).
    if (event.what == evBroadcast && event.message.command == cmListItemSelected
        && event.message.infoPtr == list) {
        clearEvent(event);
        endModal(cmOK);
    }
}

Boolean LoginDialog::valid(ushort command){
    if(!TDialog::valid(command)){
        return false;
    }

    if(command == cmOK){
        std::string selected_user = username();

        if(selected_user.empty()){
            messageBox("No account selected. Create one with \"New account\".",
                       mfInformation | mfOKButton);
            return false;
        }

        try {
            app.set_current_email_address(selected_user);
        } catch (const std::exception& e) {
            logging::log(std::string("Login failed: ") + e.what());
            messageBox(std::string("Could not log in:\n") + e.what(), mfError | mfOKButton);
            return false;
        }

        const auto outcome = syncWithProgress(app, selected_user);
        if (outcome.error) {
            const auto kind = outcome.error->kind;
            if (kind == ec::ErrorKind::Auth || kind == ec::ErrorKind::NotFound) {
                // Nothing to show without a working login: stay here
                showSyncMessage(syncErrorText(*outcome.error, selected_user), true);
                return false;
            }
            showSyncMessage(syncErrorText(*outcome.error, selected_user) +
                                "\n\nShowing the mail saved on this computer.",
                            true);
        } else {
            showSkippedFolders(outcome.skipped_folders);
        }
    }

    return true;
}

void LoginDialog::reloadAccounts(){
    TStringCollection *accountStrings = new TStringCollection(10, 10);
    for (const auto& account : get_accounts()) {
        accountStrings->insert(newStr(account.username.c_str()));
    }
    list->newList(accountStrings);
}

void LoginDialog::deleteSelected(){
    const std::string selected = username();
    if (selected.empty()) {
        messageBox("No account selected.", mfInformation | mfOKButton);
        return;
    }

    TRect r(0, 0, 60, 10);
    r.move((TProgram::deskTop->size.x - r.b.x) / 2, (TProgram::deskTop->size.y - r.b.y) / 2);
    const std::string question = "Delete the account " + selected +
        "?\n\nIts password and the mail saved on this computer are deleted too. "
        "Nothing is deleted on the server.";
    if (messageBoxRect(r, question, mfConfirmation | mfYesButton | mfNoButton) != cmYes) {
        return;
    }

    if (auto account = account_config::find(selected)) {
        try {
            credential_store::remove(selected, account->imapHost);
        } catch (const std::exception& e) {
            logging::log(std::string("Failed to remove account password: ") + e.what());
        }
    }
    app.remove_saved_mail(selected);
    if (!account_config::remove(selected)) {
        messageBox("Could not remove the account from config.json.", mfError | mfOKButton);
    }
    reloadAccounts();
    list->drawView();
}

std::vector<Account> LoginDialog::get_accounts(){
    std::vector<Account> accounts;

    std::ifstream configFile(Application::get_config_path());
    if (!configFile){
        logging::log("Failed to open config.json");
        return accounts;
    }

    // A broken config.json used to crash the whole application here
    try {
        nlohmann::json config;
        configFile >> config;
        for(auto& account : config) {
            accounts.push_back(accountFromJson(account));
        }
    } catch (const std::exception& e) {
        logging::log(std::string("Failed to read config.json: ") + e.what());
        accounts.clear();
    }

    return accounts;
}

TColorAttr LoginDialog::mapColor(uchar index) noexcept {
    TColorAttr defaultColor = TDialog::mapColor(index);
    return AppTheme::getColor(index, defaultColor);
}
