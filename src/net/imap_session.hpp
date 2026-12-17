#pragma once

// Access to an IMAP server, as much as the sync needs. VMime stays behind this
// interface (it is not included here), so the sync is tested with a fake
// server and does not depend on VMime.
//
// Threads: a session belongs to one thread, like the VMime store behind it.

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "core/env.hpp"
#include "core/error.hpp"
#include "core/types.hpp"

namespace ec::net {

// A folder from the server's LIST
struct RemoteFolder {
    FolderPath path;           // "/"-separated, e.g. "INBOX/Work"
    std::string display_name;  // the last component of the path
    SpecialUse special_use = SpecialUse::None;
    // false for \Noselect folders, which only hold other folders
    bool selectable = true;

    bool operator==(const RemoteFolder&) const = default;
};

// What SELECT tells about a folder
struct FolderStatus {
    UidValidity uid_validity;
    std::optional<Uid> uid_next;  // not every server sends it
    std::size_t message_count = 0;
    // HIGHESTMODSEQ (RFC 7162 CONDSTORE): grows with every change to the
    // folder, flags included. Only from servers with CONDSTORE, e.g. Gmail.
    std::optional<std::uint64_t> highest_modseq = {};

    bool operator==(const FolderStatus&) const = default;
};

struct MessageFlags {
    Uid uid;
    bool seen = false;

    bool operator==(const MessageFlags&) const = default;
};

class ImapSession {
public:
    virtual ~ImapSession() = default;

    // All folders of the account, the \Noselect ones included
    virtual Result<std::vector<RemoteFolder>> list_folders() = 0;

    // Opens a folder read-only, closing the one opened before. The other
    // calls below work on the open folder. NotFound if there is no such folder.
    virtual Result<FolderStatus> open_folder(const FolderPath& path) = 0;

    // The status of a folder without opening it (one STATUS command); the
    // open folder stays open. NotFound if there is no such folder.
    virtual Result<FolderStatus> folder_status(const FolderPath& path) = 0;

    // UID and flags of every message in the open folder, ascending by UID
    virtual Result<std::vector<MessageFlags>> list_messages() = 0;

    // Envelopes of the given messages of the open folder, ascending by UID.
    // MessageHeader::id and ::folder are left empty. UIDs no longer on the
    // server (deleted in the meantime) are skipped, not an error.
    virtual Result<std::vector<MessageHeader>> fetch_headers(std::span<const Uid> uids) = 0;

    // The text of a message of the open folder: its first text/plain part as
    // `text` and its first text/html part as `html`, both converted to UTF-8
    // and not parsed any further (displaying them is up to the caller).
    // std::nullopt if the message is no longer on the server. The folder is
    // open read-only, so this does not mark the message \Seen.
    virtual Result<std::optional<MessageBody>> fetch_body(Uid uid) = 0;
};

// Connects to account.imap_url and logs in with account.email and
// account.password. imaps:// uses TLS from the start; imap:// must upgrade
// with STARTTLS, otherwise the connection fails instead of sending the
// password in plain text. Server certificates are checked against the system
// CAs, or against the file in SSL_CERT_FILE when it is set (the dev server).
//
// Errors: Auth (wrong login or password), Tls (bad certificate, no TLS),
// Network (unreachable server, timeout), InvalidInput (bad URL).
Result<std::unique_ptr<ImapSession>> connect_imap(const Account& account,
                                                  const EnvLookup& env = system_env);

}  // namespace ec::net
