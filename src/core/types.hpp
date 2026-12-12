#pragma once

// Plain data shared by all backend modules. No logic here: the types only
// carry data between storage, sync, service and the frontend.

#include <chrono>
#include <compare>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ec {

// Strong ids, so e.g. a FolderId cannot be passed where a MessageId is expected.

// Row ids from the local database
struct AccountId {
    std::int64_t value = 0;
    auto operator<=>(const AccountId&) const = default;
};

struct FolderId {
    std::int64_t value = 0;
    auto operator<=>(const FolderId&) const = default;
};

struct MessageId {
    std::int64_t value = 0;
    auto operator<=>(const MessageId&) const = default;
};

// IMAP UID of a message, unique within a folder for one UidValidity
struct Uid {
    std::uint32_t value = 0;
    auto operator<=>(const Uid&) const = default;
};

// IMAP UIDVALIDITY of a folder; when it changes, all cached UIDs are invalid
struct UidValidity {
    std::uint32_t value = 0;
    auto operator<=>(const UidValidity&) const = default;
};

// Folder path with "/" as the separator, whatever the server uses, e.g. "INBOX/Work"
struct FolderPath {
    std::string value;
    auto operator<=>(const FolderPath&) const = default;
};

// RFC 6154 special-use folders, plus the INBOX
enum class SpecialUse { None, Inbox, Sent, Drafts, Trash, Junk, Archive };

struct Account {
    AccountId id;
    std::string email;
    std::string password;
    std::string imap_url;  // e.g. imaps://imap.example.com:993
    std::string smtp_url;  // e.g. smtps://smtp.example.com:465
};

struct FolderInfo {
    FolderId id;
    FolderPath path;
    std::string display_name;
    SpecialUse special_use = SpecialUse::None;
};

struct MessageHeader {
    MessageId id;
    FolderId folder;
    Uid uid;
    std::string from;
    std::vector<std::string> to;
    std::string subject;
    std::chrono::sys_seconds date{};
    bool seen = false;
};

struct MessageBody {
    std::string text;
    std::optional<std::string> html;
};

struct OutgoingMessage {
    std::vector<std::string> to;
    std::string subject;
    std::string body;
};

}  // namespace ec
