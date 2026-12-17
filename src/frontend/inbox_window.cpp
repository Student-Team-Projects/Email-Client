#include "inbox_window.hpp"
#include "email_window.hpp"
#include "app_theme.hpp"
#include "commands.hpp"
#include "sync_progress.hpp"
#include <sstream>

class UnsortedStringCollection : public TStringCollection {
public:
    UnsortedStringCollection(short aLimit, short aDelta) :
        TStringCollection(aLimit, aDelta) {}

    virtual ccIndex insert(void *item) override {
        atInsert(count, item);
        return count - 1;
    }
};

InboxWindow::InboxWindow(const TRect& bounds, Application& app) :
    TWindowInit(&InboxWindow::initFrame),
    TWindow(bounds, "Inbox", wnNoNumber),
    app(app),
    contentView(nullptr),
    vScrollBar(nullptr),
    hScrollBar(nullptr)
{
    fetchMailData();

    int listW = size.x * 0.35;
    int bottomMargin = 3;
    int margin = 1;

    TRect listArea(margin, margin, listW, size.y - bottomMargin);

    TRect scrollRect = listArea;
    scrollRect.a.x = listArea.b.x - 1;

    TRect listRect = listArea;
    listRect.b.x -= 1;

    TScrollBar* scrollBar = new TScrollBar(scrollRect);
    insert(scrollBar);

    list = new TListBox(listRect, 1, scrollBar);
    fillList();
    insert(list);

    int btnX = margin + 1;
    int btnY = size.y - 2;
    int btnW = 15;

    insert(new TButton(TRect(btnX, btnY, btnX + btnW, btnY + 2),
                       "New Email", cmNewMail, bfNormal));

    contentRect = TRect(listW + 1, margin, size.x - margin, size.y - bottomMargin);

    TRect vScrollRect(contentRect.b.x - 1, contentRect.a.y, contentRect.b.x, contentRect.b.y - 1);
    TRect hScrollRect(contentRect.a.x, contentRect.b.y - 1, contentRect.b.x - 1, contentRect.b.y);
    TRect viewRect(contentRect.a.x, contentRect.a.y, contentRect.b.x - 1, contentRect.b.y - 1);

    vScrollBar = new TScrollBar(vScrollRect);
    hScrollBar = new TScrollBar(hScrollRect);
    insert(vScrollBar);
    insert(hScrollBar);

    contentView = new HtmlTextView(viewRect, hScrollBar, vScrollBar, {});
    insert(contentView);
    // insert() focuses the last view; the arrow keys should move through the list
    list->select();

    if (!currentFolder->messages.empty()) {
        list->focusItem(0);
        list->selectItem(0);
        updateContent(0);
    }
}

InboxWindow::~InboxWindow() {
}

void InboxWindow::fillList() {
    UnsortedStringCollection* items = new UnsortedStringCollection(currentFolder->messages.size(), 10);
    for (const auto& mail : currentFolder->messages) {
        std::string label = "[ " + mail.sender + " ] " + mail.subject;
        items->insert(newStr(label.c_str()));
    }
    list->newList(items);
}

void InboxWindow::refresh() {
    // Keep the selected message selected, if it is still there
    std::string selectedUid, selectedFolder;
    const int focused = list->focused;
    if (focused >= 0 && focused < static_cast<int>(currentFolder->messages.size())) {
        selectedUid = currentFolder->messages[focused].uid;
        selectedFolder = currentFolder->messages[focused].folder;
    }

    const std::string account = app.get_current_email_address();
    const auto outcome = syncWithProgress(app, account);
    if (outcome.error) {
        showSyncMessage(syncErrorText(*outcome.error, account), true);
    } else {
        showSkippedFolders(outcome.skipped_folders);
    }

    cancelScheduledContent();
    fetchMailData();
    fillList();
    if (currentFolder->messages.empty()) {
        contentView->setLines({});
    } else {
        int index = 0;
        for (std::size_t i = 0; i < currentFolder->messages.size(); ++i) {
            const auto& mail = currentFolder->messages[i];
            if (mail.uid == selectedUid && mail.folder == selectedFolder) {
                index = static_cast<int>(i);
                break;
            }
        }
        list->focusItem(index);
        updateContent(index);
    }
    drawView();
}

void InboxWindow::fetchMailData() {
    static Folder DUMMY = {"Dummy", {}};
    mailData = app.fetch_email_headers();
    if (mailData.size() > 0) {
        currentFolder = &mailData[0];
    } else {
        currentFolder = &DUMMY;
    }
}

std::vector<StyledLine> InboxWindow::build_email_lines(const MessageHeader& mail, const EmailBodyData& body) {
    std::vector<StyledLine> doc;

    doc.push_back({{
        {"From: ", TextStyle::Bold, ""},
        {mail.sender, TextStyle::Normal, ""}
    }});
    doc.push_back({{
        {"Subject: ", TextStyle::Bold, ""},
        {mail.subject, TextStyle::Normal, ""}
    }});
    doc.push_back({{{
        "----------------------------------------", TextStyle::Quote, ""
    }}});
    doc.push_back({});

    doc.insert(doc.end(), body.htmlLines.begin(), body.htmlLines.end());

    return doc;
}

void InboxWindow::updateContent(int index) {
    if (index < 0 || index >= static_cast<int>(currentFolder->messages.size())) {
        return;
    }

    const auto& mail = currentFolder->messages[index];
    const EmailBodyData body = app.get_email_body(mail.uid, mail.folder);

    if (contentView != nullptr) {
        contentView->setLines(build_email_lines(mail, body));
    }
}

void InboxWindow::scheduleContent() {
    cancelScheduledContent();
    const int index = list->focused;
    if (index < 0 || index >= static_cast<int>(currentFolder->messages.size())) {
        return;
    }
    if (contentView != nullptr) {
        EmailBodyData loading;
        loading.htmlLines.push_back({{{"Loading...", TextStyle::Quote, ""}}});
        contentView->setLines(build_email_lines(currentFolder->messages[index], loading));
    }
    contentTimer = setTimer(contentDelayMs);
}

void InboxWindow::cancelScheduledContent() {
    if (contentTimer != nullptr) {
        killTimer(contentTimer);
        contentTimer = nullptr;
    }
}

void InboxWindow::openComposeWindow() {
    // wymiary pulpitu
    TRect r = TProgram::deskTop->getExtent();
    EmailWindow* composeWin = new EmailWindow(r, app);
    if (owner) {
        owner->insert(composeWin);
    }
}

void InboxWindow::shutDown() {
    // The subviews are deleted first, but focus changes still send events to
    // this window until it is gone: they must not reach the deleted list
    cancelScheduledContent();
    list = nullptr;
    contentView = nullptr;
    vScrollBar = nullptr;
    hScrollBar = nullptr;
    TWindow::shutDown();
}

void InboxWindow::handleEvent(TEvent& event) {
    if (list == nullptr) {  // being closed, see shutDown()
        TWindow::handleEvent(event);
        return;
    }
    if (event.what == evBroadcast && event.message.command == cmTimerExpired &&
        contentTimer != nullptr && event.message.infoPtr == contentTimer) {
        contentTimer = nullptr;
        updateContent(list->focused);
        clearEvent(event);
        return;
    }

    int oldFocus = list->focused;

    if (event.what == evCommand && event.message.command == cmNewMail) {
        openComposeWindow();
        clearEvent(event);
        return;
    }

    TWindow::handleEvent(event);

    if (list->focused != oldFocus) {
        scheduleContent();
    }
}

TColorAttr InboxWindow::mapColor(uchar index) noexcept {
    TColorAttr defaultColor = TWindow::mapColor(index);
    return AppTheme::getColor(index, defaultColor);
}
