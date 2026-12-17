#include "net/imap_session.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <format>
#include <string>
#include <utility>
#include <vmime/net/imap/IMAPFolder.hpp>
#include <vmime/net/imap/IMAPFolderStatus.hpp>
#include <vmime/vmime.hpp>

#include "logging/log.hpp"
#include "net/vmime_support.hpp"

namespace ec::net {

namespace {

const vmime::charset utf8{vmime::charsets::UTF_8};

// MailRepository refuses addresses with line breaks (they separate the
// addresses in the database), and a header with one would make a whole sync
// batch fail. A broken or hostile header may still contain them after
// unfolding, so they become spaces.
std::string single_line(std::string text) {
    std::ranges::replace(text, '\r', ' ');
    std::ranges::replace(text, '\n', ' ');
    return text;
}

std::string format_mailbox(const vmime::mailbox& mailbox) {
    auto email = mailbox.getEmail().toString();
    auto name = mailbox.getName().getConvertedText(utf8);
    if (name.empty()) return single_line(std::move(email));
    return single_line(std::format("{} <{}>", name, email));
}

std::chrono::sys_seconds to_sys_seconds(const vmime::datetime& date) {
    using namespace std::chrono;
    const year_month_day ymd{year{date.getYear()}, month{static_cast<unsigned>(date.getMonth())},
                             day{static_cast<unsigned>(date.getDay())}};
    if (!ymd.ok()) return {};
    // getZone() is the offset from UTC in minutes
    return sys_days{ymd} + hours{date.getHour()} + minutes{date.getMinute()} +
           seconds{date.getSecond()} - minutes{date.getZone()};
}

std::optional<Uid> parse_uid(const vmime::net::message::uid& uid) {
    const std::string text = uid;
    std::uint32_t value = 0;
    auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || end != text.data() + text.size()) return std::nullopt;
    return Uid{value};
}

SpecialUse to_special_use(int vmime_special_use, const FolderPath& path) {
    using Attrs = vmime::net::folderAttributes;
    // INBOX is case-insensitive (RFC 3501) and has no special-use attribute
    std::string upper = path.value;
    std::ranges::transform(upper, upper.begin(), [](unsigned char c) { return std::toupper(c); });
    if (upper == "INBOX") return SpecialUse::Inbox;

    switch (vmime_special_use) {
        case Attrs::SPECIALUSE_INBOX:   return SpecialUse::Inbox;
        case Attrs::SPECIALUSE_SENT:    return SpecialUse::Sent;
        case Attrs::SPECIALUSE_DRAFTS:  return SpecialUse::Drafts;
        case Attrs::SPECIALUSE_TRASH:   return SpecialUse::Trash;
        case Attrs::SPECIALUSE_JUNK:    return SpecialUse::Junk;
        case Attrs::SPECIALUSE_ARCHIVE: return SpecialUse::Archive;
        default:                        return SpecialUse::None;
    }
}

MessageHeader to_header(const vmime::net::message& message, Uid uid) {
    MessageHeader result;
    result.uid = uid;
    result.seen = (message.getFlags() & vmime::net::message::FLAG_SEEN) != 0;

    const auto header = message.getHeader();
    if (auto field = header->findField(vmime::fields::SUBJECT)) {
        if (auto subject = field->getValue<vmime::text>()) {
            result.subject = single_line(subject->getConvertedText(utf8));
        }
    }
    if (auto field = header->findField(vmime::fields::FROM)) {
        if (auto from = field->getValue<vmime::mailbox>()) result.from = format_mailbox(*from);
    }
    if (auto field = header->findField(vmime::fields::TO)) {
        if (auto to = field->getValue<vmime::addressList>()) {
            // Groups ("undisclosed-recipients:;") are flattened into their members
            const auto mailboxes = to->toMailboxList();
            for (std::size_t i = 0; i < mailboxes->getMailboxCount(); ++i) {
                result.to.push_back(format_mailbox(*mailboxes->getMailboxAt(i)));
            }
        }
    }
    if (auto field = header->findField(vmime::fields::DATE)) {
        if (auto date = field->getValue<vmime::datetime>()) result.date = to_sys_seconds(*date);
    }
    return result;
}

class VmimeImapSession final : public ImapSession {
public:
    VmimeImapSession(vmime::shared_ptr<vmime::net::session> session,
                     vmime::shared_ptr<vmime::net::store> store, std::string host)
        : session_(std::move(session)), store_(std::move(store)), host_(std::move(host)) {}

    VmimeImapSession(const VmimeImapSession&) = delete;
    VmimeImapSession& operator=(const VmimeImapSession&) = delete;

    ~VmimeImapSession() override {
        try {
            close_folder();
            if (store_->isConnected()) store_->disconnect();
        } catch (const std::exception& e) {
            log::warn("net: disconnecting from {} failed: {}", host_, e.what());
        }
    }

    Result<std::vector<RemoteFolder>> list_folders() override {
        try {
            std::vector<RemoteFolder> folders;
            for (const auto& folder : store_->getRootFolder()->getFolders(true)) {
                const auto attributes = folder->getAttributes();
                RemoteFolder remote;
                remote.path = FolderPath{folder->getFullPath().toString("/", utf8)};
                remote.display_name = folder->getName().getConvertedText(utf8);
                remote.special_use = to_special_use(attributes.getSpecialUse(), remote.path);
                remote.selectable =
                    (attributes.getFlags() & vmime::net::folderAttributes::FLAG_NO_OPEN) == 0;
                folders.push_back(std::move(remote));
            }
            return folders;
        } catch (const std::exception& e) {
            return std::unexpected(detail::to_error(e, "listing the folders on " + host_));
        }
    }

    Result<FolderStatus> open_folder(const FolderPath& path) override {
        try {
            close_folder();
            auto folder =
                store_->getFolder(vmime::utility::path::fromString(path.value, "/", utf8));
            if (!folder->exists()) return fail(ErrorKind::NotFound, "no folder " + path.value);
            folder->open(vmime::net::folder::MODE_READ_ONLY);
            folder_ = folder;

            auto imap = vmime::dynamicCast<vmime::net::imap::IMAPFolder>(folder);
            if (!imap) return fail(ErrorKind::InvalidInput, "not an IMAP folder");
            FolderStatus status;
            status.uid_validity = UidValidity{imap->getUIDValidity()};
            status.message_count = folder->getMessageCount();
            if (auto imap_status =
                    vmime::dynamicCast<vmime::net::imap::IMAPFolderStatus>(folder->getStatus())) {
                if (imap_status->getUIDNext() != 0) status.uid_next = Uid{imap_status->getUIDNext()};
                if (imap_status->getHighestModSeq() != 0) {
                    status.highest_modseq = imap_status->getHighestModSeq();
                }
            }
            return status;
        } catch (const vmime::exceptions::command_error& e) {
            // The server refused this folder (e.g. Gmail with some folder
            // names) but the connection is fine: only this folder is skipped,
            // not the whole sync as with a Network error
            folder_.reset();
            return fail(ErrorKind::NotFound, std::format("opening {}: the server refused it: {}",
                                                         path.value, e.response()));
        } catch (const std::exception& e) {
            folder_.reset();
            return std::unexpected(detail::to_error(e, "opening " + path.value));
        }
    }

    Result<FolderStatus> folder_status(const FolderPath& path) override {
        try {
            auto folder =
                store_->getFolder(vmime::utility::path::fromString(path.value, "/", utf8));
            auto imap_status =
                vmime::dynamicCast<vmime::net::imap::IMAPFolderStatus>(folder->getStatus());
            if (!imap_status) return fail(ErrorKind::InvalidInput, "not an IMAP folder");
            FolderStatus status;
            status.uid_validity = UidValidity{imap_status->getUIDValidity()};
            status.message_count = imap_status->getMessageCount();
            if (imap_status->getUIDNext() != 0) status.uid_next = Uid{imap_status->getUIDNext()};
            if (imap_status->getHighestModSeq() != 0) {
                status.highest_modseq = imap_status->getHighestModSeq();
            }
            return status;
        } catch (const vmime::exceptions::command_error& e) {
            return fail(ErrorKind::NotFound, std::format("status of {}: the server refused it: {}",
                                                         path.value, e.response()));
        } catch (const std::exception& e) {
            return std::unexpected(detail::to_error(e, "status of " + path.value));
        }
    }

    Result<std::vector<MessageFlags>> list_messages() override {
        if (!folder_) return fail(ErrorKind::InvalidInput, "no folder is open");
        try {
            std::vector<MessageFlags> result;
            // "1:*" is an error in an empty folder on some servers
            if (folder_->getMessageCount() == 0) return result;
            auto messages = folder_->getMessages(vmime::net::messageSet::byNumber(1, -1));
            folder_->fetchMessages(
                messages, vmime::net::fetchAttributes::UID | vmime::net::fetchAttributes::FLAGS);
            result.reserve(messages.size());
            for (const auto& message : messages) {
                auto uid = parse_uid(message->getUID());
                if (!uid) {
                    log::warn("net: skipping a message with an invalid UID in {}",
                              folder_path());
                    continue;
                }
                result.push_back(MessageFlags{
                    *uid, (message->getFlags() & vmime::net::message::FLAG_SEEN) != 0});
            }
            std::ranges::sort(result, {}, &MessageFlags::uid);
            return result;
        } catch (const std::exception& e) {
            return std::unexpected(detail::to_error(e, "listing the messages in " + folder_path()));
        }
    }

    Result<std::vector<MessageHeader>> fetch_headers(std::span<const Uid> uids) override {
        if (!folder_) return fail(ErrorKind::InvalidInput, "no folder is open");
        std::vector<MessageHeader> result;
        if (uids.empty()) return result;
        try {
            std::vector<vmime::net::message::uid> wanted;
            wanted.reserve(uids.size());
            for (Uid uid : uids) wanted.emplace_back(static_cast<unsigned long>(uid.value));

            auto messages = folder_->getMessages(vmime::net::messageSet::byUID(wanted));
            folder_->fetchMessages(messages, vmime::net::fetchAttributes::ENVELOPE |
                                                 vmime::net::fetchAttributes::UID |
                                                 vmime::net::fetchAttributes::FLAGS);
            result.reserve(messages.size());
            for (const auto& message : messages) {
                try {
                    auto uid = parse_uid(message->getUID());
                    if (!uid) continue;
                    result.push_back(to_header(*message, *uid));
                } catch (const vmime::exceptions::unfetched_object&) {
                    // Deleted on the server since it was listed: the server
                    // sent nothing for it
                }
            }
            std::ranges::sort(result, {}, &MessageHeader::uid);
            return result;
        } catch (const std::exception& e) {
            return std::unexpected(detail::to_error(e, "fetching headers from " + folder_path()));
        }
    }

    Result<std::optional<MessageBody>> fetch_body(Uid uid) override {
        if (!folder_) return fail(ErrorKind::InvalidInput, "no folder is open");
        try {
            const vmime::net::message::uid wanted(static_cast<unsigned long>(uid.value));
            auto messages = folder_->getMessages(vmime::net::messageSet::byUID(wanted));
            folder_->fetchMessages(messages, vmime::net::fetchAttributes::UID);
            if (messages.empty()) return std::optional<MessageBody>{};

            MessageBody body;
            bool has_text = false;
            const vmime::messageParser parser(messages.front()->getParsedMessage());
            for (std::size_t i = 0; i < parser.getTextPartCount(); ++i) {
                const auto& part = *parser.getTextPartAt(i);
                const auto subtype = part.getType().getSubType();
                if (subtype == vmime::mediaTypes::TEXT_HTML && !body.html) {
                    body.html = to_utf8(part);
                } else if (subtype == vmime::mediaTypes::TEXT_PLAIN && !has_text) {
                    body.text = to_utf8(part);
                    has_text = true;
                }
            }
            return std::optional<MessageBody>{std::move(body)};
        } catch (const vmime::exceptions::message_not_found&) {
            return std::optional<MessageBody>{};
        } catch (const vmime::exceptions::unfetched_object&) {
            // Deleted on the server since it was listed
            return std::optional<MessageBody>{};
        } catch (const std::exception& e) {
            return std::unexpected(detail::to_error(
                e, std::format("fetching message {} from {}", uid.value, folder_path())));
        }
    }

private:
    // The decoded text of a part (quoted-printable, base64...) in UTF-8.
    // Invalid bytes become replacement characters rather than failing the
    // whole message.
    static std::string to_utf8(const vmime::textPart& part) {
        std::string raw;
        vmime::utility::outputStreamStringAdapter out(raw);
        part.getText()->extract(out);
        out.flush();
        if (part.getCharset() == utf8) return raw;
        std::string converted;
        vmime::charsetConverterOptions options;
        options.silentlyReplaceInvalidSequences = true;
        try {
            vmime::charset::convert(raw, converted, part.getCharset(), utf8, options);
        } catch (const vmime::exception& e) {
            // An unknown charset: show the bytes as they are rather than nothing
            log::warn("net: cannot convert {} to UTF-8: {}", part.getCharset().getName(),
                      e.what());
            return raw;
        }
        return converted;
    }

    void close_folder() {
        if (folder_ && folder_->isOpen()) folder_->close(false);  // false: do not expunge
        folder_.reset();
    }

    std::string folder_path() const {
        return folder_ ? folder_->getFullPath().toString("/", utf8) : std::string{};
    }

    vmime::shared_ptr<vmime::net::session> session_;
    vmime::shared_ptr<vmime::net::store> store_;
    vmime::shared_ptr<vmime::net::folder> folder_;
    std::string host_;
};

}  // namespace

Result<std::unique_ptr<ImapSession>> connect_imap(const Account& account, const EnvLookup& env) {
    std::string host = account.imap_url;
    try {
        const vmime::utility::url url(account.imap_url);
        host = url.getHost();
        if (url.getProtocol() != "imap" && url.getProtocol() != "imaps") {
            return fail(ErrorKind::InvalidInput,
                        std::format("not an IMAP URL (imap:// or imaps://): {}", account.imap_url));
        }

        auto session = vmime::net::session::create();
        auto store = session->getStore(url);
        if (auto tls = detail::require_tls(store, env); !tls) return std::unexpected(tls.error());
        store->setProperty("options.need-authentication", true);
        store->setProperty("auth.username", account.email);
        store->setProperty("auth.password", account.password);

        store->connect();
        log::info("net: connected to {} as {}", host, account.email);
        return std::make_unique<VmimeImapSession>(std::move(session), std::move(store), host);
    } catch (const std::exception& e) {
        return std::unexpected(detail::to_error(e, "connecting to " + host));
    }
}

}  // namespace ec::net
