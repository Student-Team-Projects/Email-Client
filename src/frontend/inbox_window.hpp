#pragma once
#include "app.hpp"
#include "backend/mail_types.h"
#define Uses_TWindow
#define Uses_TInputLine
#define Uses_TEditor
#define Uses_TLabel
#define Uses_TScroller
#define Uses_TScrollBar
#define Uses_TListBox
#define Uses_TEvent
#define Uses_TStringCollection
#define Uses_TButton
#define Uses_TProgram
#define Uses_TDeskTop
#include <tvision/tv.h>
#include <vector>
#include "html_text_view.hpp"

class InboxWindow : public TWindow {
public:
    InboxWindow(const TRect& bounds, Application& app);
    virtual ~InboxWindow();

    virtual void handleEvent(TEvent& event) override;
    virtual void shutDown() override;
    // Syncs with the server and shows the updated list (F5)
    void refresh();

private:
    Application& app;
    TListBox* list;
    HtmlTextView* contentView;
    TScrollBar* vScrollBar;
    TScrollBar* hScrollBar;
    TRect contentRect;

    std::vector<Folder> mailData;
    const Folder* currentFolder;

    // Loading a message may ask the server (1-3 s on Gmail), so while the
    // user moves through the list only its From and Subject are shown, and
    // the message is loaded once the selection stays put for a moment.
    static constexpr unsigned contentDelayMs = 250;
    TTimerId contentTimer = nullptr;
    void scheduleContent();
    void cancelScheduledContent();

    void fetchMailData();
    // Fills the list with the messages of the current folder
    void fillList();
    std::vector<StyledLine> build_email_lines(const MessageHeader& mail, const EmailBodyData& body);
    void updateContent(int index);
    void setFolder(int index);
    void openComposeWindow();

    virtual TColorAttr mapColor(uchar) noexcept override;
};
