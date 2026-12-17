#pragma once
#include "backend/account.h"
#define Uses_TDialog
#define Uses_TInputLine
#define Uses_TLabel
#define Uses_TButton
#define Uses_TEvent
#define Uses_TListBox
#define Uses_TScrollBar
#define Uses_TStringCollection
#define Uses_TProgram
#define Uses_TDeskTop
#define Uses_MsgBox
#include <tvision/tv.h>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>
#include <fstream>
#include "TPasswordInputLine.hpp"
#include "commands.hpp"
#include "logging/logging.hpp"
#include "app.hpp"

class LoginDialog : public TDialog {
    Application& app;

    TListBox *list;

    std::vector<Account> get_accounts();
    // Fills the list from config.json
    void reloadAccounts();
    // Asks, then deletes the selected account from config.json, the keyring
    // and the mail saved on this computer
    void deleteSelected();
    // The account chosen with "Edit"
    std::string editTarget;

    virtual TColorAttr mapColor(uchar) noexcept override;

    virtual void handleEvent(TEvent& event) override;

    virtual Boolean valid(ushort command) override;

public:
    LoginDialog(TRect r, Application& app);
    std::string username() const;
    // After the dialog ended with cmEditAccount: the account to edit
    const std::string& accountToEdit() const { return editTarget; }
};
