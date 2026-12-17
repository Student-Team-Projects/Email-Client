#pragma once

// Brings the local mail cache (storage::MailRepository) up to date with an
// IMAP server (net::ImapSession), incrementally:
//
// - the folder list follows the server's (new folders added, deleted ones
//   removed with their messages);
// - in each folder only what changed is transferred: the envelopes of new
//   messages, the UIDs of deleted ones and changed \Seen flags. Cached
//   messages keep their ids and bodies;
// - a changed UIDVALIDITY (the server renumbered the folder) drops the cached
//   messages of that folder and fetches them again.
//
// New envelopes are fetched newest first in batches, each stored in its own
// transaction, so the newest mail is visible first and an interrupted sync
// keeps what it stored; the next sync compares UIDs again and continues.
//
// Threads: uses the repository and the session of the calling thread (a
// worker thread with its own database connection, not the UI thread).

#include <cstddef>
#include <stop_token>
#include <vector>

#include "core/error.hpp"
#include "core/types.hpp"
#include "net/imap_session.hpp"
#include "storage/mail_repository.hpp"
#include "sync/progress.hpp"

namespace ec::sync {

struct SyncOptions {
    // New envelopes fetched and stored per transaction
    std::size_t batch_size = 500;
    // Optional; see sync/progress.hpp
    ProgressCallback on_progress = {};
};

// What one folder sync changed in the cache
struct FolderSyncStats {
    FolderPath path;
    std::size_t added = 0;    // new messages stored
    std::size_t removed = 0;  // messages deleted on the server
    std::size_t updated = 0;  // messages whose \Seen flag changed
    bool reset = false;       // UIDVALIDITY changed: the folder was fetched anew
    bool unchanged = false;   // the server reported no change: not even opened

    bool operator==(const FolderSyncStats&) const = default;
};

struct FolderSyncFailure {
    FolderPath path;
    Error error;

    bool operator==(const FolderSyncFailure&) const = default;
};

struct SyncReport {
    std::vector<FolderSyncStats> synced;
    // Folders skipped because of a problem with that folder only (e.g. it was
    // deleted on the server during the sync); the others were synced
    std::vector<FolderSyncFailure> failed;
};

class MailSync {
public:
    MailSync(storage::MailRepository& repo, net::ImapSession& imap, SyncOptions options = {});

    // Updates the account's folder list from the server, then syncs every
    // folder that can hold messages. A problem with a single folder is
    // reported in SyncReport::failed and the sync goes on; a problem with the
    // connection or the database (Network, Auth, Tls, Storage) ends the sync
    // with that error. Cancelled when `stop` is requested; what was stored
    // until then stays.
    Result<SyncReport> sync_account(AccountId account, std::stop_token stop = {});

    // Syncs one folder already in the repository (e.g. from
    // MailRepository::folders, or the open one, more often than the rest)
    Result<FolderSyncStats> sync_folder(const FolderInfo& folder, std::stop_token stop = {});

private:
    // True if one STATUS shows the folder as it was at the last full sync
    Result<bool> unchanged_on_server(const FolderInfo& folder,
                                     const storage::FolderSyncState& state);
    void report_progress(const FolderPath& folder, std::size_t fetched, std::size_t to_fetch) const;

    storage::MailRepository& repo_;
    net::ImapSession& imap_;
    SyncOptions options_;
    // Position of the folder being synced, for the progress reports;
    // sync_folder on its own reports folder 0 of 1
    std::size_t folder_index_ = 0;
    std::size_t folder_count_ = 1;
};

}  // namespace ec::sync
