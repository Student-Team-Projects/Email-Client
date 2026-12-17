#pragma once

// An IMAP server in memory for the sync and service tests, recording what was
// asked of it.

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "net/imap_session.hpp"

namespace ec::test {

class FakeImap : public net::ImapSession {
public:
    struct Folder {
        net::RemoteFolder info;
        UidValidity uid_validity{1};
        std::map<std::uint32_t, MessageHeader> messages;
        std::map<std::uint32_t, MessageBody> bodies;
        std::optional<Error> open_error;
        // Set for a server with CONDSTORE; a test that changes the folder
        // raises it, like a real server would
        std::optional<std::uint64_t> highest_modseq;
    };

    Folder& add_folder(std::string path, SpecialUse use = SpecialUse::None,
                       bool selectable = true) {
        auto name = path.substr(path.rfind('/') + 1);
        folders.push_back(Folder{.info = {.path = {std::move(path)},
                                          .display_name = std::move(name),
                                          .special_use = use,
                                          .selectable = selectable},
                                 .uid_validity = UidValidity{1},
                                 .messages = {},
                                 .bodies = {},
                                 .open_error = std::nullopt,
                                 .highest_modseq = std::nullopt});
        return folders.back();
    }

    Folder& folder(const std::string& path) {
        auto it =
            std::ranges::find(folders, path, [](const Folder& f) { return f.info.path.value; });
        if (it == folders.end()) throw std::runtime_error("no folder " + path);
        return *it;
    }

    void put(const std::string& path, MessageHeader header) {
        folder(path).messages[header.uid.value] = std::move(header);
    }

    Result<std::vector<net::RemoteFolder>> list_folders() override {
        if (auto e = take_failure()) return std::unexpected(*e);
        if (list_error) return std::unexpected(*list_error);
        std::vector<net::RemoteFolder> result;
        for (const auto& f : folders) result.push_back(f.info);
        return result;
    }

    Result<net::FolderStatus> open_folder(const FolderPath& path) override {
        if (auto e = take_failure()) return std::unexpected(*e);
        opened.push_back(path.value);
        open_ = nullptr;
        auto it = std::ranges::find(folders, path, [](const Folder& f) { return f.info.path; });
        if (it == folders.end()) return fail(ErrorKind::NotFound, "no folder " + path.value);
        if (it->open_error) return std::unexpected(*it->open_error);
        open_ = &*it;
        return status_of(*it);
    }

    Result<net::FolderStatus> folder_status(const FolderPath& path) override {
        if (auto e = take_failure()) return std::unexpected(*e);
        statuses.push_back(path.value);
        auto it = std::ranges::find(folders, path, [](const Folder& f) { return f.info.path; });
        if (it == folders.end()) return fail(ErrorKind::NotFound, "no folder " + path.value);
        return status_of(*it);
    }

    Result<std::vector<net::MessageFlags>> list_messages() override {
        if (auto e = take_failure()) return std::unexpected(*e);
        if (open_ == nullptr) return fail(ErrorKind::InvalidInput, "no folder is open");
        std::vector<net::MessageFlags> result;
        for (const auto& [uid, header] : open_->messages) {
            result.push_back({.uid = Uid{uid}, .seen = header.seen});
        }
        return result;
    }

    Result<std::vector<MessageHeader>> fetch_headers(std::span<const Uid> uids) override {
        if (auto e = take_failure()) return std::unexpected(*e);
        if (open_ == nullptr) return fail(ErrorKind::InvalidInput, "no folder is open");
        std::vector<std::uint32_t> asked;
        for (Uid uid : uids) asked.push_back(uid.value);
        fetches.push_back(asked);
        if (fail_fetch_number && fetches.size() == *fail_fetch_number) {
            return fail(ErrorKind::Network, "connection lost");
        }
        std::vector<MessageHeader> result;
        for (Uid uid : uids) {
            if (auto it = open_->messages.find(uid.value); it != open_->messages.end()) {
                result.push_back(it->second);
            }
        }
        std::ranges::sort(result, {}, &MessageHeader::uid);
        return result;
    }

    Result<std::optional<MessageBody>> fetch_body(Uid uid) override {
        if (auto e = take_failure()) return std::unexpected(*e);
        if (open_ == nullptr) return fail(ErrorKind::InvalidInput, "no folder is open");
        body_fetches.push_back(uid.value);
        if (!open_->messages.contains(uid.value)) return std::optional<MessageBody>{};
        auto it = open_->bodies.find(uid.value);
        return std::optional<MessageBody>{it != open_->bodies.end() ? it->second : MessageBody{}};
    }

    std::vector<Folder> folders;
    std::optional<Error> list_error;
    // fetch_headers fails on this call (1 = the first one)
    std::optional<std::size_t> fail_fetch_number;
    // The next call of any method fails with this error (once), e.g. a
    // connection the server closed
    std::optional<Error> fail_next_call;
    // UIDs asked for by each fetch_headers call, and by fetch_body
    std::vector<std::vector<std::uint32_t>> fetches;
    std::vector<std::uint32_t> body_fetches;
    // Folders asked for by each open_folder call, and by folder_status
    std::vector<std::string> opened;
    std::vector<std::string> statuses;

private:
    static net::FolderStatus status_of(const Folder& folder) {
        net::FolderStatus status{.uid_validity = folder.uid_validity,
                                 .uid_next = Uid{1},
                                 .message_count = folder.messages.size(),
                                 .highest_modseq = folder.highest_modseq};
        if (!folder.messages.empty()) status.uid_next = Uid{folder.messages.rbegin()->first + 1};
        return status;
    }

    std::optional<Error> take_failure() {
        auto e = std::move(fail_next_call);
        fail_next_call.reset();
        return e;
    }

    Folder* open_ = nullptr;
};

// A session that forwards to a FakeImap owned by the test, so a connector can
// hand out sessions while the test keeps looking at the server
class FakeImapSession : public net::ImapSession {
public:
    explicit FakeImapSession(FakeImap& server) : server_(server) {}

    Result<std::vector<net::RemoteFolder>> list_folders() override {
        return server_.list_folders();
    }
    Result<net::FolderStatus> open_folder(const FolderPath& path) override {
        return server_.open_folder(path);
    }
    Result<net::FolderStatus> folder_status(const FolderPath& path) override {
        return server_.folder_status(path);
    }
    Result<std::vector<net::MessageFlags>> list_messages() override {
        return server_.list_messages();
    }
    Result<std::vector<MessageHeader>> fetch_headers(std::span<const Uid> uids) override {
        return server_.fetch_headers(uids);
    }
    Result<std::optional<MessageBody>> fetch_body(Uid uid) override {
        return server_.fetch_body(uid);
    }

private:
    FakeImap& server_;
};

}  // namespace ec::test
