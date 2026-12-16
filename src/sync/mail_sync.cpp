#include "sync/mail_sync.hpp"

#include <algorithm>
#include <format>
#include <span>
#include <utility>

#include "logging/log.hpp"

namespace ec::sync {

namespace {

// Errors after which syncing the other folders cannot work either
bool ends_the_sync(ErrorKind kind) {
    switch (kind) {
        case ErrorKind::Network:
        case ErrorKind::Auth:
        case ErrorKind::Tls:
        case ErrorKind::Storage:
        case ErrorKind::Cancelled: return true;
        default:                   return false;
    }
}

std::unexpected<Error> cancelled() {
    return fail(ErrorKind::Cancelled, "the sync was cancelled");
}

// The difference between the cache and the server, both sorted by UID
struct FolderDiff {
    std::vector<Uid> removed;          // cached, gone from the server
    std::vector<Uid> added;            // on the server, not cached
    std::vector<MessageHeader> seen_changed;  // cached headers with the server's \Seen
};

FolderDiff diff(std::span<const MessageHeader> cached, std::span<const net::MessageFlags> server) {
    FolderDiff result;
    auto c = cached.begin();
    auto s = server.begin();
    while (c != cached.end() || s != server.end()) {
        if (s == server.end() || (c != cached.end() && c->uid < s->uid)) {
            result.removed.push_back(c->uid);
            ++c;
        } else if (c == cached.end() || s->uid < c->uid) {
            result.added.push_back(s->uid);
            ++s;
        } else {
            if (c->seen != s->seen) {
                auto header = *c;
                header.seen = s->seen;
                result.seen_changed.push_back(std::move(header));
            }
            ++c;
            ++s;
        }
    }
    return result;
}

}  // namespace

MailSync::MailSync(storage::MailRepository& repo, net::ImapSession& imap, SyncOptions options)
    : repo_(repo), imap_(imap), options_(options) {
    if (options_.batch_size == 0) options_.batch_size = 1;
}

Result<SyncReport> MailSync::sync_account(AccountId account, std::stop_token stop) {
    auto remote = imap_.list_folders();
    if (!remote) return std::unexpected(remote.error());

    // \Noselect folders hold no messages; their subfolders are listed on their own
    std::vector<FolderInfo> wanted;
    for (auto& folder : *remote) {
        if (!folder.selectable) continue;
        wanted.push_back(FolderInfo{.id = {},
                                    .path = std::move(folder.path),
                                    .display_name = std::move(folder.display_name),
                                    .special_use = folder.special_use});
    }
    auto folders = repo_.replace_folders(account, wanted);
    if (!folders) return std::unexpected(folders.error());

    SyncReport report;
    for (const auto& folder : *folders) {
        if (stop.stop_requested()) return cancelled();
        auto stats = sync_folder(folder, stop);
        if (stats) {
            report.synced.push_back(std::move(*stats));
        } else if (ends_the_sync(stats.error().kind)) {
            return std::unexpected(stats.error());
        } else {
            log::warn("sync: skipped {}: {}", folder.path.value, stats.error().message);
            report.failed.push_back(FolderSyncFailure{folder.path, stats.error()});
        }
    }
    log::info("sync: account {} done, {} folders synced, {} failed", account.value,
              report.synced.size(), report.failed.size());
    return report;
}

Result<FolderSyncStats> MailSync::sync_folder(const FolderInfo& folder, std::stop_token stop) {
    FolderSyncStats stats{.path = folder.path};

    auto status = imap_.open_folder(folder.path);
    if (!status) return std::unexpected(status.error());
    auto state = repo_.sync_state(folder.id);
    if (!state) return std::unexpected(state.error());

    // A new UIDVALIDITY means the cached UIDs may now name other messages
    if (state->uid_validity && *state->uid_validity != status->uid_validity) {
        log::info("sync: UIDVALIDITY of {} changed, fetching it anew", folder.path.value);
        if (auto r = repo_.reset_folder(folder.id, status->uid_validity); !r) {
            return std::unexpected(r.error());
        }
        stats.reset = true;
        state->uid_next.reset();
    }
    state->uid_validity = status->uid_validity;

    auto count = repo_.message_count(folder.id);
    if (!count) return std::unexpected(count.error());
    auto cached = repo_.headers(folder.id, storage::Page{0, static_cast<std::size_t>(*count)});
    if (!cached) return std::unexpected(cached.error());
    std::ranges::sort(*cached, {}, &MessageHeader::uid);

    auto server = imap_.list_messages();
    if (!server) return std::unexpected(server.error());

    auto changes = diff(*cached, *server);
    stats.removed = changes.removed.size();
    stats.updated = changes.seen_changed.size();

    const storage::FolderSyncState final_state{status->uid_validity, status->uid_next};

    // Deletions and flag changes are small: stored at once, with the first
    // batch of new messages (or alone when there is none)
    std::vector<MessageHeader> pending = std::move(changes.seen_changed);
    std::vector<Uid> removed = std::move(changes.removed);

    // Newest first: the end of the ascending list first
    auto remaining = std::span<const Uid>(changes.added);
    do {
        if (stop.stop_requested()) return cancelled();

        const auto take = std::min(options_.batch_size, remaining.size());
        const auto batch = remaining.last(take);
        remaining = remaining.first(remaining.size() - take);

        if (!batch.empty()) {
            auto headers = imap_.fetch_headers(batch);
            if (!headers) return std::unexpected(headers.error());
            stats.added += headers->size();
            pending.insert(pending.end(), std::make_move_iterator(headers->begin()),
                           std::make_move_iterator(headers->end()));
        }

        // UIDNEXT only once everything below it is stored, so it never claims
        // more than the cache has
        const auto& batch_state = remaining.empty() ? final_state : *state;
        if (auto r = repo_.apply_sync(folder.id, batch_state, pending, removed); !r) {
            return std::unexpected(r.error());
        }
        pending.clear();
        removed.clear();
    } while (!remaining.empty());

    if (stats.added + stats.removed + stats.updated > 0 || stats.reset) {
        log::info("sync: {}: {} new, {} deleted, {} flags changed", folder.path.value, stats.added,
                  stats.removed, stats.updated);
    }
    return stats;
}

}  // namespace ec::sync
