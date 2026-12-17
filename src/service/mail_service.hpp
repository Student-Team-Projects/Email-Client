#pragma once

// What the UI needs from the mail backend, in one place: the account in use,
// syncing, and reading the cached folders, headers and bodies.
//
// Owns the database connection, and one IMAP connection that is opened on
// first use and kept for the following operations. When an operation fails
// because the connection broke (e.g. the server closed it after a while
// without use), it is opened again and the operation retried once.
//
// Threads: one thread only, like the database connection it owns.

#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <vector>

#include "core/error.hpp"
#include "core/paths.hpp"
#include "core/types.hpp"
#include "net/imap_session.hpp"
#include "storage/account_store.hpp"
#include "storage/mail_repository.hpp"
#include "storage/sqlite.hpp"
#include "sync/mail_sync.hpp"

namespace ec::service {

// Opens a logged-in IMAP session: net::connect_imap in the app, a fake in tests
using ImapConnector = std::function<Result<std::unique_ptr<net::ImapSession>>(const Account&)>;

class MailService {
public:
    // Opens the mail database in paths.data_dir (storage::open_mail_database)
    static Result<std::unique_ptr<MailService>> open(const Paths& paths,
                                                     ImapConnector connect = default_connector());

    // The database must have the current schema (storage::migrate)
    MailService(storage::Database db, ImapConnector connect);

    // The repositories refer to db_, so the service stays where it was created
    MailService(const MailService&) = delete;
    MailService& operator=(const MailService&) = delete;

    static ImapConnector default_connector();

    // Makes `account` the one the other calls work on. It is matched with
    // the database by e-mail (ignoring case): added if new, its server URLs
    // updated if they changed. The password is only kept in memory, for
    // connecting; it is never stored. Closes the connection of the previous
    // account.
    Result<AccountId> use_account(const Account& account);

    // Deletes the account and its cached mail from this computer (not from
    // the server). Nothing to do if it is not in the database.
    Result<> remove_account(std::string_view email);

    // Brings the cache up to date with the server (sync::MailSync);
    // `on_progress`, if given, is called as in sync::SyncOptions
    Result<sync::SyncReport> sync(std::stop_token stop = {},
                                  sync::ProgressCallback on_progress = {});

    // Folders of the account from the cache: the inbox first
    Result<std::vector<FolderInfo>> folders();

    // All cached headers of a folder, newest first
    Result<std::vector<MessageHeader>> headers(FolderId folder);

    // The cached message with this UID in the folder at `path`
    Result<std::optional<MessageHeader>> find_message(const FolderPath& path, Uid uid);

    // The body of a cached message: from the cache, or else fetched from the
    // server and cached, so it is downloaded only once. NotFound if the
    // message is no longer on the server.
    Result<MessageBody> body(const MessageHeader& message);

private:
    Result<AccountId> current_account() const;
    // The open connection, or a new one
    Result<net::ImapSession*> session();
    // Runs `operation` with the session; on a Network error opens a new
    // connection and runs it once more
    template <class T, class Operation>
    Result<T> with_session(Operation operation);

    storage::Database db_;
    storage::AccountStore accounts_;
    storage::MailRepository repo_;
    ImapConnector connect_;

    std::optional<Account> account_;  // with the password, in memory only
    std::unique_ptr<net::ImapSession> imap_;
    // The folder body() left open on imap_, so the next message from the same
    // folder is fetched without opening it again (each open is several round
    // trips: seconds on Gmail). Anything else using imap_ forgets it.
    std::optional<FolderPath> body_folder_;
    void drop_session();
};

}  // namespace ec::service
