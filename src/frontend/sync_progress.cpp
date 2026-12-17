#define Uses_TDialog
#define Uses_TView
#define Uses_TDrawBuffer
#define Uses_TPalette
#define Uses_TProgram
#define Uses_TApplication
#define Uses_TDeskTop
#define Uses_TScreen
#define Uses_MsgBox
#include <tvision/tv.h>

#include "sync_progress.hpp"

#include <algorithm>
#include <cstddef>
#include <exception>

#include "app_theme.hpp"

namespace {

// Two lines of text and a bar below them
class SyncProgressView : public TView {
public:
    explicit SyncProgressView(const TRect& bounds) : TView(bounds) {}

    void set(std::string first, std::string second, double fraction) {
        line1 = std::move(first);
        line2 = std::move(second);
        done = std::clamp(fraction, 0.0, 1.0);
        drawView();
    }

    void draw() override {
        const TColorAttr color = getColor(1);
        const auto width = static_cast<std::size_t>(size.x);
        const auto filled = static_cast<std::size_t>(done * static_cast<double>(width) + 0.5);
        std::string bar;
        for (std::size_t i = 0; i < width; ++i) bar += i < filled ? "\u2588" : "\u2591";

        for (int y = 0; y < size.y; ++y) {
            TDrawBuffer b;
            b.moveChar(0, ' ', color, size.x);
            if (y == 0) b.moveStr(0, line1, color, size.x);
            if (y == 1) b.moveStr(0, line2, color, size.x);
            if (y == 3) b.moveStr(0, bar, color, size.x);
            writeLine(0, y, size.x, 1, b);
        }
    }

    // Drawn like static text in the dialog
    TPalette& getPalette() const override {
        static TPalette palette("\x06", 1);
        return palette;
    }

private:
    std::string line1, line2;
    double done = 0;
};

class SyncProgressWindow : public TDialog {
public:
    explicit SyncProgressWindow(const std::string& account)
        : TWindowInit(&TDialog::initFrame), TDialog(TRect(0, 0, 62, 9), "Synchronizing") {
        options |= ofCentered;
        flags &= ~wfClose;  // the sync cannot be cancelled from here yet
        view = new SyncProgressView(TRect(2, 2, size.x - 2, size.y - 2));
        insert(view);
        view->set("Connecting to the server...", account, 0);
    }

    void report(const ec::sync::SyncProgress& p) {
        const auto count = std::max<std::size_t>(p.folder_count, 1);
        std::string folderLine = "Folder " + std::to_string(p.folder_index + 1) + " of " +
                                 std::to_string(count) + ": " + p.folder.value;
        std::string messagesLine =
            p.to_fetch == 0 ? "Checking for new messages..."
                            : "New messages: " + std::to_string(p.fetched) + " of " +
                                  std::to_string(p.to_fetch);
        const double inFolder =
            p.to_fetch == 0 ? 0.0
                            : static_cast<double>(p.fetched) / static_cast<double>(p.to_fetch);
        view->set(std::move(folderLine), std::move(messagesLine),
                  (static_cast<double>(p.folder_index) + inFolder) / static_cast<double>(count));
        // The sync runs on this thread, so the screen is updated right away
        TScreen::flushScreen();
    }

private:
    TColorAttr mapColor(uchar index) noexcept override {
        return AppTheme::getColor(index, TDialog::mapColor(index));
    }

    SyncProgressView* view;
};

}  // namespace

Application::SyncOutcome syncWithProgress(Application& app, const std::string& account) {
    auto* window = new SyncProgressWindow(account);
    // Into the application, like the modal login dialogs (execView), so it
    // is drawn above them and not hidden under them on the desktop
    TProgram::application->insert(window);
    window->drawView();
    TScreen::flushScreen();

    Application::SyncOutcome outcome;
    try {
        outcome = app.synchronize(
            [window](const ec::sync::SyncProgress& p) { window->report(p); });
    } catch (const std::exception& e) {
        outcome.error = ec::Error{ec::ErrorKind::Storage, e.what()};
    }
    TObject::destroy(window);
    return outcome;
}

std::string syncErrorText(const ec::Error& error, const std::string& account) {
    switch (error.kind) {
    case ec::ErrorKind::Auth:
        return "The server rejected the login of " + account +
               ".\nCheck the password. Gmail needs an app password, not the account password.";
    case ec::ErrorKind::Network:
        return "Could not connect to the mail server:\n" + error.message;
    case ec::ErrorKind::Tls:
        return "Secure connection to the mail server failed:\n" + error.message;
    case ec::ErrorKind::NotFound:
        return "Could not read the account " + account + ":\n" + error.message;
    default:
        return "Synchronization failed:\n" + error.message;
    }
}

void showSyncMessage(const std::string& text, bool isError) {
    TRect r(0, 0, 64, 12);
    r.move((TProgram::deskTop->size.x - r.b.x) / 2, (TProgram::deskTop->size.y - r.b.y) / 2);
    messageBoxRect(r, text, (isError ? mfError : mfWarning) | mfOKButton);
}

void showSkippedFolders(const std::vector<std::string>& folders) {
    if (folders.empty()) return;
    std::string text = "These folders could not be synchronized:\n";
    const std::size_t shown = std::min<std::size_t>(folders.size(), 5);
    for (std::size_t i = 0; i < shown; ++i) text += "\n" + folders[i];
    if (folders.size() > shown) {
        text += "\n... and " + std::to_string(folders.size() - shown) + " more";
    }
    showSyncMessage(text, false);
}
