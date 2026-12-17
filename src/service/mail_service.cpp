#include "service/mail_service.hpp"

#include <algorithm>
#include <format>
#include <utility>

#include "logging/log.hpp"
#include "storage/mail_database.hpp"

namespace ec::service {

Result<std::unique_ptr<MailService>> MailService::open(const Paths& paths, ImapConnector connect) {
    auto db = storage::open_mail_database(paths);
    if (!db) return std::unexpected(db.error());
    return std::make_unique<MailService>(std::move(*db), std::move(connect));
}

MailService::MailService(storage::Database db, ImapConnector connect)
    : db_(std::move(db)), accounts_(db_), repo_(db_), connect_(std::move(connect)) {}

ImapConnector MailService::default_connector() {
    return [](const Account& account) { return net::connect_imap(account); };
}

Result<AccountId> MailService::use_account(const Account& account) {
    auto stored = accounts_.find_by_email(account.email);
    if (!stored && stored.error().kind != ErrorKind::NotFound) {
        return std::unexpected(stored.error());
    }

    Account current = account;
    if (!stored) {
        auto added = accounts_.add(account);
        if (!added) return std::unexpected(added.error());
        current.id = added->id;
        log::info("service: added the account {} to the database", account.email);
    } else {
        current.id = stored->id;
        if (stored->imap_url != account.imap_url || stored->smtp_url != account.smtp_url ||
            stored->email != account.email) {
            if (auto r = accounts_.update(current); !r) return std::unexpected(r.error());
        }
    }

    if (!account_ || account_->id != current.id || account_->password != current.password ||
        account_->imap_url != current.imap_url) {
        drop_session();
    }
    account_ = std::move(current);
    return account_->id;
}

Result<> MailService::remove_account(std::string_view email) {
    auto stored = accounts_.find_by_email(email);
    if (!stored) {
        if (stored.error().kind == ErrorKind::NotFound) return {};
        return std::unexpected(stored.error());
    }
    if (account_ && account_->id == stored->id) {
        drop_session();
        account_.reset();
    }
    if (auto removed = accounts_.remove(stored->id); !removed) return removed;
    log::info("service: removed the account {} and its cached mail", stored->email);
    return {};
}

void MailService::drop_session() {
    imap_.reset();
    body_folder_.reset();
}

Result<AccountId> MailService::current_account() const {
    if (!account_) return fail(ErrorKind::InvalidInput, "no account is in use");
    return account_->id;
}

Result<net::ImapSession*> MailService::session() {
    if (!account_) return fail(ErrorKind::InvalidInput, "no account is in use");
    if (!imap_) {
        auto connected = connect_(*account_);
        if (!connected) return std::unexpected(connected.error());
        imap_ = std::move(*connected);
    }
    return imap_.get();
}

template <class T, class Operation>
Result<T> MailService::with_session(Operation operation) {
    for (int attempt = 1;; ++attempt) {
        auto imap = session();
        if (!imap) return std::unexpected(imap.error());
        Result<T> result = operation(**imap);
        if (result || result.error().kind != ErrorKind::Network || attempt == 2) return result;
        // Most likely the server closed a connection kept open for a while
        log::info("service: {}; connecting again", result.error().message);
        drop_session();
    }
}

Result<sync::SyncReport> MailService::sync(std::stop_token stop,
                                           sync::ProgressCallback on_progress) {
    auto account = current_account();
    if (!account) return std::unexpected(account.error());
    return with_session<sync::SyncReport>([&](net::ImapSession& imap) {
        body_folder_.reset();  // the sync opens other folders
        return sync::MailSync(repo_, imap, sync::SyncOptions{.on_progress = on_progress})
            .sync_account(*account, stop);
    });
}

Result<std::vector<FolderInfo>> MailService::folders() {
    auto account = current_account();
    if (!account) return std::unexpected(account.error());
    return repo_.folders(*account);
}

Result<std::vector<MessageHeader>> MailService::headers(FolderId folder) {
    auto count = repo_.message_count(folder);
    if (!count) return std::unexpected(count.error());
    return repo_.headers(folder, storage::Page{0, static_cast<std::size_t>(*count)});
}

Result<std::optional<MessageHeader>> MailService::find_message(const FolderPath& path, Uid uid) {
    auto all = folders();
    if (!all) return std::unexpected(all.error());
    auto folder = std::ranges::find(*all, path, &FolderInfo::path);
    if (folder == all->end()) return std::optional<MessageHeader>{};
    return repo_.find_message(folder->id, uid);
}

Result<MessageBody> MailService::body(const MessageHeader& message) {
    auto cached = repo_.body(message.id);
    if (!cached) return std::unexpected(cached.error());
    if (*cached) return std::move(**cached);

    auto all = folders();
    if (!all) return std::unexpected(all.error());
    auto folder = std::ranges::find(*all, message.folder, &FolderInfo::id);
    if (folder == all->end()) {
        return fail(ErrorKind::NotFound, std::format("no folder with id {}", message.folder.value));
    }

    auto fetched =
        with_session<std::optional<MessageBody>>(
            [&](net::ImapSession& imap) -> Result<std::optional<MessageBody>> {
                if (body_folder_ != folder->path) {
                    body_folder_.reset();
                    if (auto opened = imap.open_folder(folder->path); !opened) {
                        return std::unexpected(opened.error());
                    }
                    body_folder_ = folder->path;
                }
                auto body = imap.fetch_body(message.uid);
                if (!body) body_folder_.reset();  // open it again next time
                return body;
            });
    if (!fetched) return std::unexpected(fetched.error());
    if (!*fetched) {
        return fail(ErrorKind::NotFound,
                    std::format("message {} is no longer in {}", message.uid.value,
                                folder->path.value));
    }

    if (auto stored = repo_.store_body(message.id, **fetched); !stored) {
        // Still worth showing; it is fetched again next time
        log::warn("service: could not cache a message body: {}", stored.error().message);
    }
    return std::move(**fetched);
}

}  // namespace ec::service
