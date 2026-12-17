#pragma once

// Syncing the current account from the login dialogs: a window with a
// progress bar while it runs, and the messages about what went wrong.

#include <string>
#include <vector>

#include "app.hpp"

// Syncs the current account (Application::synchronize) while a window shows
// which folder is synced and how many new messages are stored. Shows no
// message itself: the caller decides, e.g. to stay on the login dialog.
Application::SyncOutcome syncWithProgress(Application& app, const std::string& account);

// What to tell the user about a failed sync of `account`
std::string syncErrorText(const ec::Error& error, const std::string& account);

// A message box large enough for a server's error message
void showSyncMessage(const std::string& text, bool isError);

// Tells which folders were skipped, if any
void showSkippedFolders(const std::vector<std::string>& folders);
