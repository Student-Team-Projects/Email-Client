#pragma once
#include "app.hpp"
#include "commands.hpp"
#include <thread>
#include <condition_variable>

#define Uses_TApplication
#define Uses_TStatusDef
#define Uses_TStatusItem
#define Uses_TKeys
#define Uses_TStatusLine
#define Uses_TDeskTop
#define Uses_TCommandSet
#include <tvision/tv.h>

class Application;
/*
* Main frontend class contains layouts, and classes wrapping the layouts and synchronization logic.
*/
class Application_frontend : public TApplication {
public:
    Application_frontend(Application& app);
    void synchronize();
    void refresh_emails();

    // Login, then the inbox; again from the login after "Accounts" (F3)
    virtual void run() override;
    virtual void handleEvent(TEvent& event) override;

    bool loginSucceeded;

private:
    void set_email_body_dim(bool value);
    static TStatusLine* initStatusLine(TRect T);
    // Commands that need a logged in account
    static TCommandSet accountCommands();
    // Asks before an unsent email is lost; true to go on
    bool confirmDiscardDrafts();
    void closeAllWindows();

    // Set by "Accounts" (F3), so run() goes back to the login
    bool switchRequested = false;

    Application& app;

    std::condition_variable synch_cv;
    std::mutex synch_m;
    static inline constexpr std::size_t synch_time_in_seconds = 30;
};
