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
#include "support/fake_imap.hpp"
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

using test::FakeImap;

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

// --- skipping folders that did not change (CONDSTORE's HIGHESTMODSEQ)

TEST_F(MailSyncTest, StoresHighestModseqAfterAFullSync) {
    imap.folder("INBOX").highest_modseq = 7;
    imap.put("INBOX", message(1));

    sync_ok();

    auto state = repo.sync_state(local_folder("INBOX").id);
    ASSERT_TRUE(state);
    EXPECT_EQ(state->highest_modseq, 7u);
}

TEST_F(MailSyncTest, UnchangedFolderIsNotOpened) {
    imap.folder("INBOX").highest_modseq = 7;
    imap.put("INBOX", message(1));
    sync_ok();
    imap.opened.clear();

    auto report = sync_ok();

    EXPECT_THAT(imap.statuses, ElementsAre("INBOX"));
    EXPECT_THAT(imap.opened, IsEmpty());
    ASSERT_EQ(report.synced.size(), 1u);
    EXPECT_EQ(report.synced[0], (FolderSyncStats{.path = {"INBOX"}, .unchanged = true}));
}

TEST_F(MailSyncTest, ChangedFlagRaisesModseqAndIsSynced) {
    imap.folder("INBOX").highest_modseq = 7;
    imap.put("INBOX", message(1));
    sync_ok();
    imap.folder("INBOX").messages[1].seen = true;
    imap.folder("INBOX").highest_modseq = 8;

    auto report = sync_ok();

    ASSERT_EQ(report.synced.size(), 1u);
    EXPECT_EQ(report.synced[0].updated, 1u);
    EXPECT_TRUE(cached("INBOX")[0].seen);
    EXPECT_EQ(repo.sync_state(local_folder("INBOX").id)->highest_modseq, 8u);
}

TEST_F(MailSyncTest, NewMessageRaisesModseqAndIsFetched) {
    imap.folder("INBOX").highest_modseq = 7;
    imap.put("INBOX", message(1));
    sync_ok();
    imap.put("INBOX", message(2));
    imap.folder("INBOX").highest_modseq = 8;

    sync_ok();

    EXPECT_THAT(cached_uids("INBOX"), ElementsAre(1, 2));
}

TEST_F(MailSyncTest, ServerWithoutCondstoreIsAlwaysSyncedInFull) {
    imap.put("INBOX", message(1));
    sync_ok();
    imap.opened.clear();

    sync_ok();

    EXPECT_THAT(imap.statuses, IsEmpty());
    EXPECT_THAT(imap.opened, ElementsAre("INBOX"));
}

TEST_F(MailSyncTest, CacheThatLostMessagesIsSyncedInFull) {
    imap.folder("INBOX").highest_modseq = 7;
    imap.put("INBOX", message(1));
    imap.put("INBOX", message(2));
    sync_ok();
    const auto inbox = local_folder("INBOX").id;
    auto state = repo.sync_state(inbox);
    ASSERT_TRUE(state);
    const std::vector<Uid> lost{Uid{1}};
    ASSERT_TRUE(repo.apply_sync(inbox, *state, {}, lost));

    sync_ok();

    EXPECT_THAT(cached_uids("INBOX"), ElementsAre(1, 2));
}

TEST_F(MailSyncTest, InterruptedSyncDoesNotStoreHighestModseq) {
    imap.folder("INBOX").highest_modseq = 7;
    for (std::uint32_t uid = 1; uid <= 5; ++uid) imap.put("INBOX", message(uid));
    imap.fail_fetch_number = 2;

    MailSync sync(repo, imap, SyncOptions{.batch_size = 2});
    ASSERT_FALSE(sync.sync_account(account));
    EXPECT_EQ(repo.sync_state(local_folder("INBOX").id)->highest_modseq, std::nullopt);

    imap.fail_fetch_number.reset();
    sync_ok(SyncOptions{.batch_size = 2});

    EXPECT_THAT(cached_uids("INBOX"), ElementsAre(1, 2, 3, 4, 5));
    EXPECT_EQ(repo.sync_state(local_folder("INBOX").id)->highest_modseq, 7u);
}

TEST_F(MailSyncTest, ChangedUidValidityForgetsHighestModseq) {
    imap.folder("INBOX").highest_modseq = 7;
    imap.put("INBOX", message(1));
    sync_ok();
    imap.folder("INBOX").uid_validity = UidValidity{2};
    imap.folder("INBOX").highest_modseq = 3;  // a new folder counts anew

    auto report = sync_ok();

    ASSERT_EQ(report.synced.size(), 1u);
    EXPECT_TRUE(report.synced[0].reset);
    EXPECT_EQ(repo.sync_state(local_folder("INBOX").id)->highest_modseq, 3u);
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

TEST_F(MailSyncTest, ReportsProgressPerFolderAndBatch) {
    for (std::uint32_t uid = 1; uid <= 5; ++uid) imap.put("INBOX", message(uid));
    imap.add_folder("Archive");
    imap.put("Archive", message(1));

    std::vector<SyncProgress> reports;
    sync_ok(SyncOptions{.batch_size = 2,
                        .on_progress = [&](const SyncProgress& p) { reports.push_back(p); }});

    const FolderPath inbox{"INBOX"}, archive{"Archive"};
    EXPECT_THAT(reports, ElementsAre(SyncProgress{0, 2, inbox, 0, 0},  // folder started
                                     SyncProgress{0, 2, inbox, 0, 5},  // compared with the server
                                     SyncProgress{0, 2, inbox, 2, 5},  // after each batch
                                     SyncProgress{0, 2, inbox, 4, 5},
                                     SyncProgress{0, 2, inbox, 5, 5},
                                     SyncProgress{1, 2, archive, 0, 0},
                                     SyncProgress{1, 2, archive, 0, 1},
                                     SyncProgress{1, 2, archive, 1, 1}));
}

TEST_F(MailSyncTest, ReportsNothingNewWhenUpToDate) {
    imap.put("INBOX", message(1));
    sync_ok();

    std::vector<SyncProgress> reports;
    sync_ok(SyncOptions{.on_progress = [&](const SyncProgress& p) { reports.push_back(p); }});

    const FolderPath inbox{"INBOX"};
    EXPECT_THAT(reports, ElementsAre(SyncProgress{0, 1, inbox, 0, 0}, SyncProgress{0, 1, inbox, 0, 0}));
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
