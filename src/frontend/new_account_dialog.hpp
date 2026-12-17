#pragma once
#define Uses_TDialog
#define Uses_TInputLine
#define Uses_TLabel
#define Uses_TButton
#define Uses_TStaticText
#define Uses_TEvent
#define Uses_MsgBox
#include <tvision/tv.h>
#include <nlohmann/json.hpp>
#include <string>
#include <fstream>
#include <optional>
#include "TPasswordInputLine.hpp"
#include "commands.hpp"
#include "app.hpp"
#include "logging/logging.hpp"

class NewAccountDialog : public TDialog {
    Application& app;

    TInputLine *user;
    TPasswordInputLine *pass;
    TInputLine *smtpHost;
    TInputLine *imapHost;

    bool add_account(const Account& new_account);
    // Undoes add_account, when the first sync of the new account failed
    void remove_account(const Account& account);
    bool validate(const Account& account, bool passwordRequired = true);
    // Edit mode: saves the changed servers and password of `original`
    bool save_changes();

    // The account being edited; empty when creating one
    std::optional<Account> original;

    virtual TColorAttr mapColor(uchar) noexcept override;

    virtual void handleEvent(TEvent& event) override;

    virtual Boolean valid(ushort command) override;

public:
    // Creates an account, or edits `editing` (without its password) if given
    NewAccountDialog(TRect r, Application& app, const Account* editing = nullptr);
    Account account() const;
};
