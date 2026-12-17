#include "app_frontend.hpp"
#include "email_window.hpp"
#include "login_dialog.hpp"
#include "new_account_dialog.hpp"
#include "inbox_window.hpp"
#include "account_config.hpp"

Application_frontend::Application_frontend(Application& app) :
    TProgInit(&Application_frontend::initStatusLine, &Application_frontend::initMenuBar, &Application_frontend::initDeskTop),
    loginSucceeded(false), app(app) {
}


TStatusLine* Application_frontend::initStatusLine(TRect r){
    logging::log("app_frontend_init_status_line");
    r.a.y = r.b.y-1;
    return new TStatusLine(r,
        *new TStatusDef(0, 0xFFFF) +
            *new TStatusItem("~Alt-X~ Exit", kbAltX, cmQuit) +
            *new TStatusItem("~F2~ New email", kbF2, cmNewMail) +
            *new TStatusItem("~F3~ Accounts", kbF3, cmSwitchAccount) +
            *new TStatusItem("~F5~ Refresh", kbF5, cmRefresh) +
            *new TStatusItem(0, kbF10, cmMenu)
            );
}

TCommandSet Application_frontend::accountCommands(){
    TCommandSet commands;
    commands += cmNewMail;
    commands += cmSwitchAccount;
    commands += cmRefresh;
    return commands;
}

void Application_frontend::run(){
    logging::log("app_frontend_run");
    TCommandSet commands = accountCommands();
    for (;;) {
        TRect r = deskTop->getExtent();
        r = r.grow(0,1);
        disableCommands(commands);

        ushort status=cmLogin;
        std::string toEdit;
        do{
            TDialog *dlg;
            LoginDialog *login = nullptr;
            if(status == cmLogin){
                dlg = login = new LoginDialog(r,app);
            } else if(status == cmNewAccount){
                dlg = new NewAccountDialog(r,app);
            } else {  // cmEditAccount
                auto account = account_config::find(toEdit);
                if (!account) {
                    status = cmLogin;
                    continue;
                }
                dlg = new NewAccountDialog(r, app, &*account);
            }
            status = execView(dlg);
            if (status == cmEditAccount && login != nullptr) toEdit = login->accountToEdit();
            destroy(dlg);
        } while(status!=cmOK && status!=cmCancel);

        if (status != cmOK) return;  // "Exit"
        loginSucceeded = true;
        enableCommands(commands);

        deskTop->insert(new InboxWindow(deskTop->getExtent(), app));
        switchRequested = false;
        TApplication::run();  // until Alt-X, or "Accounts" (F3)

        closeAllWindows();
        if (!switchRequested) return;
    }
}

void Application_frontend::handleEvent(TEvent& event){
    if (event.what == evCommand && event.message.command == cmSwitchAccount) {
        clearEvent(event);
        if (confirmDiscardDrafts()) {
            switchRequested = true;
            endModal(cmSwitchAccount);
        }
        return;
    }
    if (event.what == evCommand && event.message.command == cmRefresh) {
        clearEvent(event);
        // From any window: the inbox is refreshed
        TView* inbox = deskTop->firstThat(
            [](TView* view, void*) -> Boolean { return dynamic_cast<InboxWindow*>(view) != nullptr; },
            nullptr);
        if (inbox != nullptr) static_cast<InboxWindow*>(inbox)->refresh();
        return;
    }
    TApplication::handleEvent(event);
}

bool Application_frontend::confirmDiscardDrafts(){
    TView* draft = deskTop->firstThat(
        [](TView* view, void*) -> Boolean {
            auto* window = dynamic_cast<EmailWindow*>(view);
            return window != nullptr && window->hasDraft();
        },
        nullptr);
    if (draft == nullptr) return true;
    return messageBox("Discard the email you are writing?",
                      mfConfirmation | mfYesButton | mfNoButton) == cmYes;
}

void Application_frontend::closeAllWindows(){
    std::vector<TView*> windows;
    deskTop->forEach(
        [](TView* view, void* found) {
            if (dynamic_cast<TWindow*>(view) != nullptr) {
                static_cast<std::vector<TView*>*>(found)->push_back(view);
            }
        },
        &windows);
    for (TView* window : windows) destroy(window);
}

/** Synchronize the mailbox once.
 * Call this method when user requests to refresh the mailbox.
 */
void Application_frontend::synchronize(){
    logging::log("app_frontend_synchronize");
    synch_cv.notify_one();
}

void Application_frontend::refresh_emails(){}
