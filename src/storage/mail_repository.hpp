#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "core/error.hpp"
#include "core/types.hpp"
#include "storage/sqlite.hpp"

namespace ec::storage {

// What the cache knows about a folder on the server: UIDVALIDITY, UIDNEXT and
// HIGHESTMODSEQ from the last sync. All empty for a folder never synced.
struct FolderSyncState {
    std::optional<UidValidity> uid_validity;
    std::optional<Uid> uid_next;
    std::optional<std::uint64_t> highest_modseq = {};

    bool operator==(const FolderSyncState&) const = default;
};

// A slice of a list, e.g. the rows of the message list on screen
struct Page {
    std::size_t offset = 0;
    std::size_t limit = 0;
};

// Folders, message headers and bodies of the mail database. Every method is
// atomic: a write either happens completely or not at all. Called inside a
// Transaction of the caller, the methods become part of it (savepoints), e.g.
// to reset a folder and store its first sync in one go.
//
// Same threading rules as Database: one thread only. The UI thread reads
// through its own Database and MailRepository; writes come from the workers'.
class MailRepository {
public:
    explicit MailRepository(Database& db) : db_(db), statements_(db) {}

    // Makes the account's folders the given ones (e.g. the server's LIST),
    // matched by path: adds the new ones, updates the names and special use of
    // existing ones (keeping their sync state and messages) and deletes the
    // rest with their messages. The ids in `folders` are ignored. Returns the
    // folders as folders() would. NotFound if there is no such account.
    Result<std::vector<FolderInfo>> replace_folders(AccountId account,
                                                    std::span<const FolderInfo> folders);

    // The inbox, then the other special-use folders (drafts, sent, archive,
    // junk, trash), then the rest by path
    Result<std::vector<FolderInfo>> folders(AccountId account);

    // NotFound if there is no such folder
    Result<FolderSyncState> sync_state(FolderId folder);

    // UIDs of the cached messages, ascending; empty for an unknown folder.
    // Compared with the server's UIDs, gives the messages deleted on the server.
    Result<std::vector<Uid>> uids(FolderId folder);

    Result<std::int64_t> message_count(FolderId folder);

    // Stores the result of one sync of a folder in one transaction: deletes
    // the `removed` messages (with their bodies), inserts or updates `upserted`
    // (matched by UID, so an updated message keeps its id and cached body) and
    // sets the sync state. The id and folder of the headers are ignored.
    // NotFound if there is no such folder; InvalidInput if an address contains
    // a line break. On any error nothing is changed.
    Result<> apply_sync(FolderId folder, const FolderSyncState& state,
                        std::span<const MessageHeader> upserted, std::span<const Uid> removed);

    // For a changed UIDVALIDITY: deletes all messages of the folder, sets the
    // new UIDVALIDITY and clears UIDNEXT. NotFound if there is no such folder.
    Result<> reset_folder(FolderId folder, UidValidity uid_validity);

    // Headers of a folder, newest first (by date, then by UID); empty for an
    // unknown folder or a page past the end
    Result<std::vector<MessageHeader>> headers(FolderId folder, Page page);

    // NotFound if there is no such message
    Result<MessageHeader> header(MessageId message);

    // The message with this UID in the folder; std::nullopt if it is not cached
    Result<std::optional<MessageHeader>> find_message(FolderId folder, Uid uid);

    // std::nullopt if the body is not cached (yet)
    Result<std::optional<MessageBody>> body(MessageId message);

    // Caches (or replaces) the body of a message. NotFound if there is no such message.
    Result<> store_body(MessageId message, const MessageBody& body);

    // NotFound if there is no such message
    Result<> set_seen(MessageId message, bool seen);

private:
    Result<> upsert_message(FolderId folder, const MessageHeader& header);
    Result<> remove_message(FolderId folder, Uid uid);
    Result<bool> folder_exists(FolderId folder);

    Database& db_;
    StatementCache statements_;
};

}  // namespace ec::storage
