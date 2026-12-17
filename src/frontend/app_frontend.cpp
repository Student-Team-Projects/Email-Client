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
            *new TStatusItem(0, kbF10, cmMenu)
            );
}

void Application_frontend::run(){
    logging::log("app_frontend_run");
    TRect r = deskTop->getExtent();
    r = r.grow(0,1);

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

    if (status == cmOK) {
        loginSucceeded = true;

        TRect r = deskTop->getExtent();
        InboxWindow* inbox = new InboxWindow(r, app);
        deskTop->insert(inbox);
        TApplication::run();

    } else loginSucceeded = false;
}

/** Synchronize the mailbox once.
 * Call this method when user requests to refresh the mailbox.
 */
void Application_frontend::synchronize(){
    logging::log("app_frontend_synchronize");
    synch_cv.notify_one();
}

void Application_frontend::refresh_emails(){}
