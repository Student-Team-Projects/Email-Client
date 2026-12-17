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
    // Back to "folder 0 of 1" for sync_folder on its own, however this ends
    struct ResetPosition {
        MailSync& sync;
        ~ResetPosition() {
            sync.folder_index_ = 0;
            sync.folder_count_ = 1;
        }
    } reset_position{*this};
    folder_count_ = folders->size();
    for (std::size_t i = 0; i < folders->size(); ++i) {
        const auto& folder = (*folders)[i];
        if (stop.stop_requested()) return cancelled();
        folder_index_ = i;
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
    log::info("sync: account {} done, {} folders synced ({} unchanged), {} failed",
              account.value, report.synced.size(),
              std::ranges::count(report.synced, true, &FolderSyncStats::unchanged),
              report.failed.size());
    return report;
}

Result<FolderSyncStats> MailSync::sync_folder(const FolderInfo& folder, std::stop_token stop) {
    FolderSyncStats stats{.path = folder.path};
    report_progress(folder.path, 0, 0);

    auto state = repo_.sync_state(folder.id);
    if (!state) return std::unexpected(state.error());
    auto unchanged = unchanged_on_server(folder, *state);
    if (!unchanged) return std::unexpected(unchanged.error());
    if (*unchanged) {
        stats.unchanged = true;
        return stats;
    }

    auto status = imap_.open_folder(folder.path);
    if (!status) return std::unexpected(status.error());

    // A new UIDVALIDITY means the cached UIDs may now name other messages
    if (state->uid_validity && *state->uid_validity != status->uid_validity) {
        log::info("sync: UIDVALIDITY of {} changed, fetching it anew", folder.path.value);
        if (auto r = repo_.reset_folder(folder.id, status->uid_validity); !r) {
            return std::unexpected(r.error());
        }
        stats.reset = true;
        state->uid_next.reset();
        state->highest_modseq.reset();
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
    const std::size_t to_fetch = changes.added.size();
    report_progress(folder.path, 0, to_fetch);
    stats.removed = changes.removed.size();
    stats.updated = changes.seen_changed.size();

    // HIGHESTMODSEQ is stored only with the last batch: from then on the cache
    // holds everything up to it. It was read before the flags were listed, so
    // a change in between only makes the next sync look at the folder again.
    const storage::FolderSyncState final_state{status->uid_validity, status->uid_next,
                                               status->highest_modseq};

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
        if (!batch.empty()) report_progress(folder.path, stats.added, to_fetch);
    } while (!remaining.empty());

    if (stats.added + stats.removed + stats.updated > 0 || stats.reset) {
        log::info("sync: {}: {} new, {} deleted, {} flags changed", folder.path.value, stats.added,
                  stats.removed, stats.updated);
    }
    return stats;
}

// With CONDSTORE (RFC 7162) every change to a folder (new or deleted
// messages, changed flags) raises its HIGHESTMODSEQ. If it is still what the
// last full sync stored, one STATUS replaces opening the folder and listing
// the flags of all its messages: several round trips and, for a big folder,
// a long reply. Servers without CONDSTORE are always synced in full.
Result<bool> MailSync::unchanged_on_server(const FolderInfo& folder,
                                           const storage::FolderSyncState& state) {
    if (!state.highest_modseq || !state.uid_validity) return false;
    auto status = imap_.folder_status(folder.path);
    if (!status) return std::unexpected(status.error());
    if (status->highest_modseq != state.highest_modseq ||
        status->uid_validity != *state.uid_validity || status->uid_next != state.uid_next) {
        return false;
    }
    // A cache that lost messages (or kept extra ones) is synced in full
    auto count = repo_.message_count(folder.id);
    if (!count) return std::unexpected(count.error());
    return status->message_count == static_cast<std::size_t>(*count);
}

void MailSync::report_progress(const FolderPath& folder, std::size_t fetched,
                               std::size_t to_fetch) const {
    if (!options_.on_progress) return;
    options_.on_progress(SyncProgress{.folder_index = folder_index_,
                                      .folder_count = folder_count_,
                                      .folder = folder,
                                      .fetched = fetched,
                                      .to_fetch = to_fetch});
}

}  // namespace ec::sync
