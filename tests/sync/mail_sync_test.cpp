#include "sync/mail_sync.hpp"

#include <algorithm>
#include <cstdint>
#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <map>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <vector>

#include "storage/account_store.hpp"
#include "support/test_database.hpp"

namespace ec::sync {
namespace {

using ::testing::ElementsAre;
using ::testing::IsEmpty;

MessageHeader message(std::uint32_t uid, bool seen = false) {
    return MessageHeader{
        .id = {},
        .folder = {},
        .uid = Uid{uid},
        .from = "Bob <bob@example.com>",
        .to = {"alice@example.com"},
        .subject = "message " + std::to_string(uid),
        .date = std::chrono::sys_seconds{std::chrono::seconds{1'700'000'000 + uid}},
        .seen = seen,
    };
}

// An IMAP server in memory, recording what the sync asked for
class FakeImap : public net::ImapSession {
public:
    struct Folder {
        net::RemoteFolder info;
        UidValidity uid_validity{1};
        std::map<std::uint32_t, MessageHeader> messages;
        std::optional<Error> open_error;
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
                                 .open_error = std::nullopt});
        return folders.back();
    }

    Folder& folder(const std::string& path) {
        auto it = std::ranges::find(folders, path, [](const Folder& f) { return f.info.path.value; });
        if (it == folders.end()) throw std::runtime_error("no folder " + path);
        return *it;
    }

    void put(const std::string& path, MessageHeader header) {
        folder(path).messages[header.uid.value] = std::move(header);
    }

    Result<std::vector<net::RemoteFolder>> list_folders() override {
        if (list_error) return std::unexpected(*list_error);
        std::vector<net::RemoteFolder> result;
        for (const auto& f : folders) result.push_back(f.info);
        return result;
    }

    Result<net::FolderStatus> open_folder(const FolderPath& path) override {
        open_ = nullptr;
        auto it = std::ranges::find(folders, path, [](const Folder& f) { return f.info.path; });
        if (it == folders.end()) return fail(ErrorKind::NotFound, "no folder " + path.value);
        if (it->open_error) return std::unexpected(*it->open_error);
        open_ = &*it;
        net::FolderStatus status{.uid_validity = it->uid_validity,
                                 .uid_next = Uid{1},
                                 .message_count = it->messages.size()};
        if (!it->messages.empty()) status.uid_next = Uid{it->messages.rbegin()->first + 1};
        return status;
    }

    Result<std::vector<net::MessageFlags>> list_messages() override {
        if (open_ == nullptr) return fail(ErrorKind::InvalidInput, "no folder is open");
        std::vector<net::MessageFlags> result;
        for (const auto& [uid, header] : open_->messages) {
            result.push_back({.uid = Uid{uid}, .seen = header.seen});
        }
        return result;
    }

    Result<std::vector<MessageHeader>> fetch_headers(std::span<const Uid> uids) override {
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

    std::vector<Folder> folders;
    std::optional<Error> list_error;
    // fetch_headers fails on this call (1 = the first one)
    std::optional<std::size_t> fail_fetch_number;
    // UIDs asked for by each fetch_headers call
    std::vector<std::vector<std::uint32_t>> fetches;

private:
    Folder* open_ = nullptr;
};

class MailSyncTest : public ::testing::Test {
protected:
    void SetUp() override {
        auto added = storage::AccountStore(db).add(Account{.id = {},
                                                           .email = "alice@example.com",
                                                           .password = "p",
                                                           .imap_url = "imaps://i",
                                                           .smtp_url = "smtps://s"});
        ASSERT_TRUE(added);
        account = added->id;
        imap.add_folder("INBOX", SpecialUse::Inbox);
    }

    SyncReport sync_ok(SyncOptions options = {}) {
        MailSync sync(repo, imap, options);
        auto report = sync.sync_account(account);
        if (!report) throw std::runtime_error(report.error().message);
        return *report;
    }

    FolderInfo local_folder(const std::string& path) {
        auto folders = repo.folders(account);
        if (!folders) throw std::runtime_error(folders.error().message);
        auto it = std::ranges::find(*folders, FolderPath{path}, &FolderInfo::path);
        if (it == folders->end()) throw std::runtime_error("no local folder " + path);
        return *it;
    }

    std::vector<MessageHeader> cached(const std::string& path) {
        auto headers = repo.headers(local_folder(path).id, storage::Page{0, 1000});
        if (!headers) throw std::runtime_error(headers.error().message);
        return *headers;
    }

    // UIDs in the cache, ascending
    std::vector<std::uint32_t> cached_uids(const std::string& path) {
        auto uids = repo.uids(local_folder(path).id);
        if (!uids) throw std::runtime_error(uids.error().message);
        std::vector<std::uint32_t> values;
        for (Uid uid : *uids) values.push_back(uid.value);
        return values;
    }

    std::vector<std::string> local_paths() {
        auto folders = repo.folders(account);
        if (!folders) throw std::runtime_error(folders.error().message);
        std::vector<std::string> paths;
        for (const auto& f : *folders) paths.push_back(f.path.value);
        return paths;
    }

    storage::Database db = test::migrated_database();
    storage::MailRepository repo{db};
    FakeImap imap;
    AccountId account;
};

TEST_F(MailSyncTest, FirstSyncStoresTheFoldersAndAllHeaders) {
    imap.add_folder("Sent", SpecialUse::Sent);
    imap.put("INBOX", message(1));
    imap.put("INBOX", message(2, true));
    imap.put("Sent", message(7));

    auto report = sync_ok();

    EXPECT_THAT(local_paths(), ElementsAre("INBOX", "Sent"));
    EXPECT_EQ(local_folder("Sent").special_use, SpecialUse::Sent);
    EXPECT_THAT(cached_uids("INBOX"), ElementsAre(1, 2));
    EXPECT_THAT(cached_uids("Sent"), ElementsAre(7));
    // Newest first, as stored by the repository
    auto inbox = cached("INBOX");
    ASSERT_EQ(inbox.size(), 2u);
    EXPECT_EQ(inbox[0].subject, "message 2");
    EXPECT_TRUE(inbox[0].seen);
    EXPECT_EQ(inbox[1].from, "Bob <bob@example.com>");
    EXPECT_FALSE(inbox[1].seen);
    ASSERT_EQ(report.synced.size(), 2u);
    EXPECT_EQ(report.synced[0], (FolderSyncStats{.path = {"INBOX"}, .added = 2}));
    EXPECT_THAT(report.failed, IsEmpty());
}

TEST_F(MailSyncTest, StoresUidValidityAndUidNext) {
    imap.folder("INBOX").uid_validity = UidValidity{42};
    imap.put("INBOX", message(5));

    sync_ok();

    auto state = repo.sync_state(local_folder("INBOX").id);
    ASSERT_TRUE(state);
    EXPECT_EQ(state->uid_validity, UidValidity{42});
    EXPECT_EQ(state->uid_next, Uid{6});
}

TEST_F(MailSyncTest, SyncWithoutChangesFetchesNoHeaders) {
    imap.put("INBOX", message(1));
    sync_ok();
    imap.fetches.clear();

    auto report = sync_ok();

    EXPECT_THAT(imap.fetches, IsEmpty());
    ASSERT_EQ(report.synced.size(), 1u);
    EXPECT_EQ(report.synced[0], (FolderSyncStats{.path = {"INBOX"}}));
}

TEST_F(MailSyncTest, FetchesOnlyTheNewMessages) {
    imap.put("INBOX", message(1));
    imap.put("INBOX", message(2));
    sync_ok();
    imap.fetches.clear();
    imap.put("INBOX", message(3));
    imap.put("INBOX", message(4));

    auto report = sync_ok();

    EXPECT_THAT(imap.fetches, ElementsAre(ElementsAre(3, 4)));
    EXPECT_THAT(cached_uids("INBOX"), ElementsAre(1, 2, 3, 4));
    EXPECT_EQ(report.synced[0].added, 2u);
}

TEST_F(MailSyncTest, RemovesMessagesDeletedOnTheServer) {
    imap.put("INBOX", message(1));
    imap.put("INBOX", message(2));
    imap.put("INBOX", message(3));
    sync_ok();
    imap.folder("INBOX").messages.erase(2);

    auto report = sync_ok();

    EXPECT_THAT(cached_uids("INBOX"), ElementsAre(1, 3));
    EXPECT_EQ(report.synced[0].removed, 1u);
}

TEST_F(MailSyncTest, UpdatesTheSeenFlagAndKeepsTheIdAndCachedBody) {
    imap.put("INBOX", message(1));
    sync_ok();
    const auto before = cached("INBOX").at(0);
    ASSERT_TRUE(repo.store_body(before.id, MessageBody{.text = "hello", .html = std::nullopt}));
    imap.folder("INBOX").messages[1].seen = true;
    imap.fetches.clear();

    auto report = sync_ok();

    const auto after = cached("INBOX").at(0);
    EXPECT_TRUE(after.seen);
    EXPECT_EQ(after.id, before.id);
    auto body = repo.body(after.id);
    ASSERT_TRUE(body);
    ASSERT_TRUE(body->has_value());
    EXPECT_EQ((*body)->text, "hello");
    EXPECT_THAT(imap.fetches, IsEmpty());
    EXPECT_EQ(report.synced[0].updated, 1u);
}

TEST_F(MailSyncTest, ChangedUidValidityFetchesTheFolderAnew) {
    imap.put("INBOX", message(1));
    imap.put("INBOX", message(2));
    sync_ok();
    // The server renumbered the folder: UID 1 is now another message
    auto& inbox = imap.folder("INBOX");
    inbox.uid_validity = UidValidity{2};
    inbox.messages.clear();
    auto renumbered = message(1);
    renumbered.subject = "renumbered";
    imap.put("INBOX", renumbered);
    imap.fetches.clear();

    auto report = sync_ok();

    EXPECT_THAT(imap.fetches, ElementsAre(ElementsAre(1)));
    auto headers = cached("INBOX");
    ASSERT_EQ(headers.size(), 1u);
    EXPECT_EQ(headers[0].subject, "renumbered");
    EXPECT_TRUE(report.synced[0].reset);
    auto state = repo.sync_state(local_folder("INBOX").id);
    ASSERT_TRUE(state);
    EXPECT_EQ(state->uid_validity, UidValidity{2});
}

TEST_F(MailSyncTest, FolderListFollowsTheServer) {
    imap.add_folder("Old");
    imap.put("Old", message(1));
    sync_ok();
    imap.folders.erase(imap.folders.begin() + 1);
    imap.add_folder("Projects", SpecialUse::None, /*selectable=*/false);
    imap.add_folder("Projects/Email");

    sync_ok();

    // "Old" is gone with its messages; the \Noselect parent is not stored
    EXPECT_THAT(local_paths(), ElementsAre("INBOX", "Projects/Email"));
}

TEST_F(MailSyncTest, ProblemWithOneFolderIsReportedAndTheOthersAreSynced) {
    imap.add_folder("Broken").open_error = Error{ErrorKind::NotFound, "deleted meanwhile"};
    imap.add_folder("Fine");
    imap.put("Fine", message(1));

    auto report = sync_ok();

    ASSERT_EQ(report.failed.size(), 1u);
    EXPECT_EQ(report.failed[0].path, FolderPath{"Broken"});
    EXPECT_EQ(report.failed[0].error.kind, ErrorKind::NotFound);
    EXPECT_EQ(report.synced.size(), 2u);
    EXPECT_THAT(cached_uids("Fine"), ElementsAre(1));
}

TEST_F(MailSyncTest, ConnectionProblemEndsTheSync) {
    imap.folder("INBOX").open_error = Error{ErrorKind::Network, "connection reset"};
    imap.add_folder("Other");

    MailSync sync(repo, imap);
    auto report = sync.sync_account(account);

    ASSERT_FALSE(report);
    EXPECT_EQ(report.error().kind, ErrorKind::Network);
}

TEST_F(MailSyncTest, FailedFolderListLeavesTheCacheAlone) {
    imap.put("INBOX", message(1));
    sync_ok();
    imap.list_error = Error{ErrorKind::Network, "offline"};

    MailSync sync(repo, imap);
    auto report = sync.sync_account(account);

    ASSERT_FALSE(report);
    EXPECT_EQ(report.error().kind, ErrorKind::Network);
    EXPECT_THAT(cached_uids("INBOX"), ElementsAre(1));
}

TEST_F(MailSyncTest, FetchesNewMessagesNewestFirstInBatches) {
    for (std::uint32_t uid = 1; uid <= 5; ++uid) imap.put("INBOX", message(uid));

    sync_ok(SyncOptions{.batch_size = 2});

    EXPECT_THAT(imap.fetches, ElementsAre(ElementsAre(4, 5), ElementsAre(2, 3), ElementsAre(1)));
    EXPECT_THAT(cached_uids("INBOX"), ElementsAre(1, 2, 3, 4, 5));
}

TEST_F(MailSyncTest, InterruptedSyncKeepsStoredBatchesAndContinuesNextTime) {
    for (std::uint32_t uid = 1; uid <= 5; ++uid) imap.put("INBOX", message(uid));
    imap.fail_fetch_number = 2;

    MailSync sync(repo, imap, SyncOptions{.batch_size = 2});
    auto first = sync.sync_account(account);

    ASSERT_FALSE(first);
    EXPECT_EQ(first.error().kind, ErrorKind::Network);
    // The newest batch was stored; UIDNEXT is not claimed yet
    EXPECT_THAT(cached_uids("INBOX"), ElementsAre(4, 5));
    auto state = repo.sync_state(local_folder("INBOX").id);
    ASSERT_TRUE(state);
    EXPECT_EQ(state->uid_next, std::nullopt);

    imap.fail_fetch_number.reset();
    imap.fetches.clear();
    sync_ok(SyncOptions{.batch_size = 2});

    EXPECT_THAT(imap.fetches, ElementsAre(ElementsAre(2, 3), ElementsAre(1)));
    EXPECT_THAT(cached_uids("INBOX"), ElementsAre(1, 2, 3, 4, 5));
}

TEST_F(MailSyncTest, StopRequestCancelsTheSync) {
    imap.put("INBOX", message(1));
    std::stop_source stop;
    stop.request_stop();

    MailSync sync(repo, imap);
    auto report = sync.sync_account(account, stop.get_token());

    ASSERT_FALSE(report);
    EXPECT_EQ(report.error().kind, ErrorKind::Cancelled);
    EXPECT_THAT(cached_uids("INBOX"), IsEmpty());
}

TEST_F(MailSyncTest, EmptyFolderIsSyncedWithoutFetching) {
    auto report = sync_ok();

    EXPECT_THAT(imap.fetches, IsEmpty());
    EXPECT_THAT(cached_uids("INBOX"), IsEmpty());
    ASSERT_EQ(report.synced.size(), 1u);
}

}  // namespace
}  // namespace ec::sync
