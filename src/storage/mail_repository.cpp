#include "storage/mail_repository.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <limits>
#include <map>
#include <set>
#include <sqlite3.h>
#include <string>
#include <utility>

namespace ec::storage {

namespace {

// Codes of folders.special_use. Stored in the database, so they never change;
// their order is also the order of the special-use folders in folders().
std::int64_t special_use_code(SpecialUse use) {
    switch (use) {
        case SpecialUse::None:    return 0;
        case SpecialUse::Inbox:   return 1;
        case SpecialUse::Drafts:  return 2;
        case SpecialUse::Sent:    return 3;
        case SpecialUse::Archive: return 4;
        case SpecialUse::Junk:    return 5;
        case SpecialUse::Trash:   return 6;
    }
    return 0;
}

SpecialUse special_use_from_code(std::int64_t code) {
    switch (code) {
        case 1:  return SpecialUse::Inbox;
        case 2:  return SpecialUse::Drafts;
        case 3:  return SpecialUse::Sent;
        case 4:  return SpecialUse::Archive;
        case 5:  return SpecialUse::Junk;
        case 6:  return SpecialUse::Trash;
        default: return SpecialUse::None;
    }
}

constexpr char address_separator = '\n';

Result<std::string> join_addresses(const std::vector<std::string>& addresses) {
    std::string joined;
    for (std::size_t i = 0; i < addresses.size(); ++i) {
        if (addresses[i].find_first_of("\r\n") != std::string::npos) {
            return fail(ErrorKind::InvalidInput, "an address contains a line break");
        }
        if (i > 0) joined += address_separator;
        joined += addresses[i];
    }
    return joined;
}

std::vector<std::string> split_addresses(std::string_view joined) {
    std::vector<std::string> addresses;
    if (joined.empty()) return addresses;
    std::size_t start = 0;
    while (true) {
        const auto end = joined.find(address_separator, start);
        addresses.emplace_back(joined.substr(start, end - start));
        if (end == std::string_view::npos) return addresses;
        start = end + 1;
    }
}

std::int64_t to_sql(std::size_t value) {
    return static_cast<std::int64_t>(
        std::min<std::size_t>(value, std::numeric_limits<std::int64_t>::max()));
}

std::optional<std::uint32_t> to_sql(std::optional<UidValidity> value) {
    return value.transform([](UidValidity v) { return v.value; });
}

std::optional<std::uint32_t> to_sql(std::optional<Uid> value) {
    return value.transform([](Uid v) { return v.value; });
}

// RFC 7162 keeps mod-sequences below 2^63, so they fit an SQLite INTEGER
std::optional<std::int64_t> to_sql(std::optional<std::uint64_t> value) {
    return value.transform([](std::uint64_t v) {
        return static_cast<std::int64_t>(
            std::min<std::uint64_t>(v, std::numeric_limits<std::int64_t>::max()));
    });
}

constexpr std::string_view folder_columns = "SELECT id, path, display_name, special_use";

FolderInfo read_folder(const Statement& stmt) {
    return FolderInfo{
        .id = FolderId{stmt.column_int64(0)},
        .path = FolderPath{stmt.column_text(1)},
        .display_name = stmt.column_text(2),
        .special_use = special_use_from_code(stmt.column_int64(3)),
    };
}

constexpr std::string_view header_columns =
    "SELECT id, folder_id, uid, from_addr, to_addrs, subject, date, seen";

MessageHeader read_header(const Statement& stmt) {
    return MessageHeader{
        .id = MessageId{stmt.column_int64(0)},
        .folder = FolderId{stmt.column_int64(1)},
        .uid = Uid{static_cast<std::uint32_t>(stmt.column_int64(2))},
        .from = stmt.column_text(3),
        .to = split_addresses(stmt.column_text(4)),
        .subject = stmt.column_text(5),
        .date = std::chrono::sys_seconds{std::chrono::seconds{stmt.column_int64(6)}},
        .seen = stmt.column_int64(7) != 0,
    };
}

std::unexpected<Error> no_folder(FolderId folder) {
    return fail(ErrorKind::NotFound, std::format("no folder with id {}", folder.value));
}

std::unexpected<Error> no_message(MessageId message) {
    return fail(ErrorKind::NotFound, std::format("no message with id {}", message.value));
}

}  // namespace

// == Folders ================================================================

Result<std::vector<FolderInfo>> MailRepository::replace_folders(
    AccountId account, std::span<const FolderInfo> folders) {
    auto tx = Transaction::begin(db_);
    if (!tx) return std::unexpected(tx.error());

    {
        auto stmt = statements_.get("SELECT 1 FROM accounts WHERE id = ?");
        if (!stmt) return std::unexpected(stmt.error());
        (*stmt)->bind(1, account.value);
        auto row = (*stmt)->step();
        if (!row) return std::unexpected(row.error());
        if (!*row) {
            return fail(ErrorKind::NotFound, std::format("no account with id {}", account.value));
        }
    }

    std::map<std::string, FolderId, std::less<>> existing;
    {
        auto stmt = statements_.get("SELECT path, id FROM folders WHERE account_id = ?");
        if (!stmt) return std::unexpected(stmt.error());
        (*stmt)->bind(1, account.value);
        while (true) {
            auto row = (*stmt)->step();
            if (!row) return std::unexpected(row.error());
            if (!*row) break;
            existing.emplace((*stmt)->column_text(0), FolderId{(*stmt)->column_int64(1)});
        }
    }

    {
        auto stmt = statements_.get(
            "INSERT INTO folders (account_id, path, display_name, special_use) "
            "VALUES (?, ?, ?, ?) "
            "ON CONFLICT (account_id, path) DO UPDATE SET "
            "display_name = excluded.display_name, special_use = excluded.special_use");
        if (!stmt) return std::unexpected(stmt.error());
        for (const auto& folder : folders) {
            (*stmt)
                ->bind(1, account.value)
                .bind(2, folder.path.value)
                .bind(3, folder.display_name)
                .bind(4, special_use_code(folder.special_use));
            if (auto r = (*stmt)->run(); !r) return std::unexpected(r.error());
            (*stmt)->reset();
            existing.erase(folder.path.value);
        }
    }

    // What is left of the existing folders is gone from the server
    {
        auto stmt = statements_.get("DELETE FROM folders WHERE id = ?");
        if (!stmt) return std::unexpected(stmt.error());
        for (const auto& [path, id] : existing) {
            (*stmt)->bind(1, id.value);
            if (auto r = (*stmt)->run(); !r) return std::unexpected(r.error());
            (*stmt)->reset();
        }
    }

    auto result = this->folders(account);
    if (!result) return result;
    if (auto r = tx->commit(); !r) return std::unexpected(r.error());
    return result;
}

Result<std::vector<FolderInfo>> MailRepository::folders(AccountId account) {
    // Special-use code 0 (none) last, 1 (inbox) first
    static const std::string sql = std::format(
        "{} FROM folders WHERE account_id = ? "
        "ORDER BY special_use = 0, special_use, path",
        folder_columns);
    auto stmt = statements_.get(sql);
    if (!stmt) return std::unexpected(stmt.error());
    (*stmt)->bind(1, account.value);
    std::vector<FolderInfo> result;
    while (true) {
        auto row = (*stmt)->step();
        if (!row) return std::unexpected(row.error());
        if (!*row) return result;
        result.push_back(read_folder(**stmt));
    }
}

Result<FolderSyncState> MailRepository::sync_state(FolderId folder) {
    auto stmt = statements_.get(
        "SELECT uid_validity, uid_next, highest_modseq FROM folders WHERE id = ?");
    if (!stmt) return std::unexpected(stmt.error());
    (*stmt)->bind(1, folder.value);
    auto row = (*stmt)->step();
    if (!row) return std::unexpected(row.error());
    if (!*row) return no_folder(folder);
    FolderSyncState state;
    if (auto v = (*stmt)->column_optional_int64(0)) {
        state.uid_validity = UidValidity{static_cast<std::uint32_t>(*v)};
    }
    if (auto v = (*stmt)->column_optional_int64(1)) {
        state.uid_next = Uid{static_cast<std::uint32_t>(*v)};
    }
    if (auto v = (*stmt)->column_optional_int64(2); v && *v >= 0) {
        state.highest_modseq = static_cast<std::uint64_t>(*v);
    }
    return state;
}

Result<bool> MailRepository::folder_exists(FolderId folder) {
    auto stmt = statements_.get("SELECT 1 FROM folders WHERE id = ?");
    if (!stmt) return std::unexpected(stmt.error());
    (*stmt)->bind(1, folder.value);
    return (*stmt)->step();
}

// == Messages ===============================================================

Result<std::vector<Uid>> MailRepository::uids(FolderId folder) {
    auto stmt = statements_.get("SELECT uid FROM messages WHERE folder_id = ? ORDER BY uid");
    if (!stmt) return std::unexpected(stmt.error());
    (*stmt)->bind(1, folder.value);
    std::vector<Uid> result;
    while (true) {
        auto row = (*stmt)->step();
        if (!row) return std::unexpected(row.error());
        if (!*row) return result;
        result.push_back(Uid{static_cast<std::uint32_t>((*stmt)->column_int64(0))});
    }
}

Result<std::int64_t> MailRepository::message_count(FolderId folder) {
    auto stmt = statements_.get("SELECT count(*) FROM messages WHERE folder_id = ?");
    if (!stmt) return std::unexpected(stmt.error());
    (*stmt)->bind(1, folder.value);
    auto row = (*stmt)->step();
    if (!row) return std::unexpected(row.error());
    return *row ? (*stmt)->column_int64(0) : 0;
}

Result<> MailRepository::upsert_message(FolderId folder, const MessageHeader& header) {
    auto to = join_addresses(header.to);
    if (!to) return std::unexpected(to.error());
    auto stmt = statements_.get(
        "INSERT INTO messages (folder_id, uid, from_addr, to_addrs, subject, date, seen) "
        "VALUES (?, ?, ?, ?, ?, ?, ?) "
        "ON CONFLICT (folder_id, uid) DO UPDATE SET "
        "from_addr = excluded.from_addr, to_addrs = excluded.to_addrs, "
        "subject = excluded.subject, date = excluded.date, seen = excluded.seen");
    if (!stmt) return std::unexpected(stmt.error());
    (*stmt)
        ->bind(1, folder.value)
        .bind(2, header.uid.value)
        .bind(3, header.from)
        .bind(4, *to)
        .bind(5, header.subject)
        .bind(6, std::int64_t{header.date.time_since_epoch().count()})
        .bind(7, header.seen ? 1 : 0);
    return (*stmt)->run();
}

Result<> MailRepository::remove_message(FolderId folder, Uid uid) {
    auto stmt = statements_.get("DELETE FROM messages WHERE folder_id = ? AND uid = ?");
    if (!stmt) return std::unexpected(stmt.error());
    (*stmt)->bind(1, folder.value).bind(2, uid.value);
    return (*stmt)->run();
}

Result<> MailRepository::apply_sync(FolderId folder, const FolderSyncState& state,
                                    std::span<const MessageHeader> upserted,
                                    std::span<const Uid> removed) {
    auto tx = Transaction::begin(db_);
    if (!tx) return std::unexpected(tx.error());

    auto exists = folder_exists(folder);
    if (!exists) return std::unexpected(exists.error());
    if (!*exists) return no_folder(folder);

    for (const auto uid : removed) {
        if (auto r = remove_message(folder, uid); !r) return r;
    }
    for (const auto& header : upserted) {
        if (auto r = upsert_message(folder, header); !r) return r;
    }

    auto stmt = statements_.get(
        "UPDATE folders SET uid_validity = ?, uid_next = ?, highest_modseq = ? WHERE id = ?");
    if (!stmt) return std::unexpected(stmt.error());
    (*stmt)
        ->bind(1, to_sql(state.uid_validity))
        .bind(2, to_sql(state.uid_next))
        .bind(3, to_sql(state.highest_modseq))
        .bind(4, folder.value);
    if (auto r = (*stmt)->run(); !r) return r;

    return tx->commit();
}

Result<> MailRepository::reset_folder(FolderId folder, UidValidity uid_validity) {
    auto tx = Transaction::begin(db_);
    if (!tx) return std::unexpected(tx.error());
    {
        auto stmt =
            statements_.get("UPDATE folders SET uid_validity = ?, uid_next = NULL, "
                            "highest_modseq = NULL WHERE id = ?");
        if (!stmt) return std::unexpected(stmt.error());
        (*stmt)->bind(1, uid_validity.value).bind(2, folder.value);
        if (auto r = (*stmt)->run(); !r) return r;
        if (db_.changes() == 0) return no_folder(folder);
    }
    {
        auto stmt = statements_.get("DELETE FROM messages WHERE folder_id = ?");
        if (!stmt) return std::unexpected(stmt.error());
        (*stmt)->bind(1, folder.value);
        if (auto r = (*stmt)->run(); !r) return r;
    }
    return tx->commit();
}

Result<std::vector<MessageHeader>> MailRepository::headers(FolderId folder, Page page) {
    static const std::string sql = std::format(
        "{} FROM messages WHERE folder_id = ? ORDER BY date DESC, uid DESC LIMIT ? OFFSET ?",
        header_columns);
    auto stmt = statements_.get(sql);
    if (!stmt) return std::unexpected(stmt.error());
    (*stmt)->bind(1, folder.value).bind(2, to_sql(page.limit)).bind(3, to_sql(page.offset));
    std::vector<MessageHeader> result;
    result.reserve(std::min<std::size_t>(page.limit, 1000));
    while (true) {
        auto row = (*stmt)->step();
        if (!row) return std::unexpected(row.error());
        if (!*row) return result;
        result.push_back(read_header(**stmt));
    }
}

Result<MessageHeader> MailRepository::header(MessageId message) {
    static const std::string sql = std::format("{} FROM messages WHERE id = ?", header_columns);
    auto stmt = statements_.get(sql);
    if (!stmt) return std::unexpected(stmt.error());
    (*stmt)->bind(1, message.value);
    auto row = (*stmt)->step();
    if (!row) return std::unexpected(row.error());
    if (!*row) return no_message(message);
    return read_header(**stmt);
}

Result<std::optional<MessageHeader>> MailRepository::find_message(FolderId folder, Uid uid) {
    static const std::string sql =
        std::format("{} FROM messages WHERE folder_id = ? AND uid = ?", header_columns);
    auto stmt = statements_.get(sql);
    if (!stmt) return std::unexpected(stmt.error());
    (*stmt)->bind(1, folder.value).bind(2, uid.value);
    auto row = (*stmt)->step();
    if (!row) return std::unexpected(row.error());
    if (!*row) return std::optional<MessageHeader>{};
    return read_header(**stmt);
}

Result<> MailRepository::set_seen(MessageId message, bool seen) {
    auto stmt = statements_.get("UPDATE messages SET seen = ? WHERE id = ?");
    if (!stmt) return std::unexpected(stmt.error());
    (*stmt)->bind(1, seen ? 1 : 0).bind(2, message.value);
    if (auto r = (*stmt)->run(); !r) return r;
    if (db_.changes() == 0) return no_message(message);
    return {};
}

// == Bodies =================================================================

Result<std::optional<MessageBody>> MailRepository::body(MessageId message) {
    auto stmt = statements_.get("SELECT text, html FROM bodies WHERE message_id = ?");
    if (!stmt) return std::unexpected(stmt.error());
    (*stmt)->bind(1, message.value);
    auto row = (*stmt)->step();
    if (!row) return std::unexpected(row.error());
    if (!*row) return std::optional<MessageBody>{};
    return MessageBody{
        .text = (*stmt)->column_text(0),
        .html = (*stmt)->column_optional_text(1),
    };
}

Result<> MailRepository::store_body(MessageId message, const MessageBody& body) {
    auto stmt = statements_.get(
        "INSERT INTO bodies (message_id, text, html, fetched_at) VALUES (?, ?, ?, ?) "
        "ON CONFLICT (message_id) DO UPDATE SET "
        "text = excluded.text, html = excluded.html, fetched_at = excluded.fetched_at");
    if (!stmt) return std::unexpected(stmt.error());
    const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
    (*stmt)
        ->bind(1, message.value)
        .bind(2, body.text)
        .bind(3, body.html)
        .bind(4, std::int64_t{now.time_since_epoch().count()});
    if (auto r = (*stmt)->run(); !r) {
        if (db_.last_error_code() == SQLITE_CONSTRAINT_FOREIGNKEY) return no_message(message);
        return r;
    }
    return {};
}

}  // namespace ec::storage
