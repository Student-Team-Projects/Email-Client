#include "storage/mail_repository.hpp"

#include <algorithm>
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include "storage/account_store.hpp"
#include "support/test_database.hpp"

namespace ec::storage {
namespace {

using ::testing::ElementsAre;

FolderInfo folder(std::string path, SpecialUse use = SpecialUse::None) {
    auto name = path;
    return FolderInfo{
        .id = {}, .path = {std::move(path)}, .display_name = std::move(name), .special_use = use};
}

MessageHeader message(std::uint32_t uid, std::int64_t date, std::string subject = "subject") {
    return MessageHeader{
        .id = {},
        .folder = {},
        .uid = Uid{uid},
        .from = "alice@example.com",
        .to = {"bob@example.com"},
        .subject = std::move(subject),
        .date = std::chrono::sys_seconds{std::chrono::seconds{date}},
        .seen = false,
    };
}

std::vector<std::uint32_t> uid_values(const std::vector<MessageHeader>& headers) {
    std::vector<std::uint32_t> values;
    for (const auto& h : headers) values.push_back(h.uid.value);
    return values;
}

std::vector<std::string> paths(const std::vector<FolderInfo>& folders) {
    std::vector<std::string> result;
    for (const auto& f : folders) result.push_back(f.path.value);
    return result;
}

class MailRepositoryTest : public ::testing::Test {
protected:
    void SetUp() override {
        auto added = AccountStore(db).add(Account{.id = {},
                                                  .email = "alice@example.com",
                                                  .password = "p",
                                                  .imap_url = "imaps://i",
                                                  .smtp_url = "smtps://s"});
        ASSERT_TRUE(added);
        account = added->id;
        const FolderInfo list[] = {folder("INBOX", SpecialUse::Inbox), folder("Other")};
        auto folders = repo.replace_folders(account, list);
        ASSERT_TRUE(folders);
        ASSERT_EQ(folders->size(), 2u);
        inbox = (*folders)[0].id;
        other = (*folders)[1].id;
    }

    // The single message with this UID in the inbox
    MessageHeader stored(std::uint32_t uid) {
        auto headers = repo.headers(inbox, Page{0, 1000});
        EXPECT_TRUE(headers);
        auto it = std::ranges::find(*headers, Uid{uid}, &MessageHeader::uid);
        if (it == headers->end()) throw std::runtime_error("no such message");
        return *it;
    }

    bool body_cached(MessageId id) {
        auto body = repo.body(id);
        EXPECT_TRUE(body);
        return body && body->has_value();
    }

    Database db = test::migrated_database();
    MailRepository repo{db};
    AccountId account;
    FolderId inbox;
    FolderId other;
};

// == Folders ================================================================

TEST_F(MailRepositoryTest, ReplaceFoldersAddsUpdatesAndRemovesFolders) {
    const FolderInfo list[] = {
        folder("INBOX", SpecialUse::Inbox),
        FolderInfo{.id = {},
                   .path = {"Sent"},
                   .display_name = "Sent mail",
                   .special_use = SpecialUse::Sent},
        // "Other" is gone
    };
    // Changed: the inbox gets a new name
    auto changed = list[0];
    changed.display_name = "Odebrane";
    const FolderInfo replaced[] = {changed, list[1]};

    auto folders = repo.replace_folders(account, replaced);

    ASSERT_TRUE(folders);
    ASSERT_EQ(folders->size(), 2u);
    EXPECT_EQ((*folders)[0].id, inbox);  // the same folder, matched by path
    EXPECT_EQ((*folders)[0].display_name, "Odebrane");
    EXPECT_EQ((*folders)[1].path.value, "Sent");
    EXPECT_EQ((*folders)[1].display_name, "Sent mail");
    EXPECT_EQ((*folders)[1].special_use, SpecialUse::Sent);
    EXPECT_EQ(repo.sync_state(other).error().kind, ErrorKind::NotFound);
}

TEST_F(MailRepositoryTest, ReplaceFoldersKeepsTheSyncStateAndMessagesOfExistingFolders) {
    const FolderSyncState state{UidValidity{7}, Uid{11}, 123};
    const auto header = message(10, 100);
    ASSERT_TRUE(repo.apply_sync(inbox, state, std::span(&header, 1), {}));
    const FolderInfo list[] = {folder("INBOX", SpecialUse::Inbox), folder("Other")};

    ASSERT_TRUE(repo.replace_folders(account, list));

    EXPECT_EQ(repo.sync_state(inbox), state);
    EXPECT_EQ(repo.message_count(inbox), 1);
}

TEST_F(MailRepositoryTest, ReplaceFoldersDeletesTheMessagesOfRemovedFolders) {
    const auto header = message(1, 100);
    ASSERT_TRUE(repo.apply_sync(other, {}, std::span(&header, 1), {}));
    const FolderInfo list[] = {folder("INBOX", SpecialUse::Inbox)};

    ASSERT_TRUE(repo.replace_folders(account, list));

    EXPECT_EQ(repo.message_count(other), 0);
}

TEST_F(MailRepositoryTest, ReplaceFoldersOfAMissingAccountIsNotFound) {
    const FolderInfo list[] = {folder("INBOX", SpecialUse::Inbox)};
    auto r = repo.replace_folders(AccountId{42}, list);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().kind, ErrorKind::NotFound);
}

TEST_F(MailRepositoryTest, FoldersListTheInboxThenSpecialUseFoldersThenTheRestByPath) {
    const FolderInfo list[] = {
        folder("Zeta"),
        folder("Trash", SpecialUse::Trash),
        folder("Archive", SpecialUse::Archive),
        folder("Alpha/Beta"),
        folder("Sent", SpecialUse::Sent),
        folder("INBOX", SpecialUse::Inbox),
        folder("Drafts", SpecialUse::Drafts),
        folder("Alpha"),
        folder("Spam", SpecialUse::Junk),
    };

    auto folders = repo.replace_folders(account, list);

    ASSERT_TRUE(folders);
    EXPECT_THAT(paths(*folders), ElementsAre("INBOX", "Drafts", "Sent", "Archive", "Spam", "Trash",
                                             "Alpha", "Alpha/Beta", "Zeta"));
    EXPECT_EQ(paths(*repo.folders(account)), paths(*folders));
}

TEST_F(MailRepositoryTest, FoldersOfAnotherAccountAreSeparate) {
    auto bob = AccountStore(db).add(Account{
        .id = {}, .email = "bob@example.com", .password = "p", .imap_url = "i", .smtp_url = "s"});
    ASSERT_TRUE(bob);
    const FolderInfo list[] = {folder("INBOX", SpecialUse::Inbox)};
    auto bob_folders = repo.replace_folders(bob->id, list);
    ASSERT_TRUE(bob_folders);

    EXPECT_NE((*bob_folders)[0].id, inbox);
    EXPECT_EQ(repo.folders(account)->size(), 2u);
}

TEST_F(MailRepositoryTest, NewFolderHasNoSyncState) {
    EXPECT_EQ(repo.sync_state(inbox), FolderSyncState{});
    EXPECT_EQ(repo.sync_state(FolderId{42}).error().kind, ErrorKind::NotFound);
}

// == apply_sync =============================================================

TEST_F(MailRepositoryTest, ApplySyncInsertsUpdatesAndRemovesInOneCall) {
    const MessageHeader first[] = {message(1, 100), message(2, 200), message(3, 300)};
    ASSERT_TRUE(repo.apply_sync(inbox, {UidValidity{5}, Uid{4}}, first, {}));
    const auto id_of_2 = stored(2).id;

    auto updated = message(2, 200, "changed");
    updated.seen = true;
    const MessageHeader second[] = {updated, message(4, 400)};
    const Uid removed[] = {Uid{1}, Uid{99}};  // 99 is not cached: ignored
    ASSERT_TRUE(repo.apply_sync(inbox, {UidValidity{5}, Uid{5}}, second, removed));

    EXPECT_THAT(*repo.uids(inbox), ElementsAre(Uid{2}, Uid{3}, Uid{4}));
    EXPECT_EQ(repo.message_count(inbox), 3);
    const auto two = stored(2);
    EXPECT_EQ(two.id, id_of_2);  // updated in place
    EXPECT_EQ(two.subject, "changed");
    EXPECT_TRUE(two.seen);
    EXPECT_EQ(repo.sync_state(inbox), (FolderSyncState{UidValidity{5}, Uid{5}}));
}

TEST_F(MailRepositoryTest, ApplySyncKeepsTheBodyOfAnUpdatedMessage) {
    const auto header = message(1, 100);
    ASSERT_TRUE(repo.apply_sync(inbox, {}, std::span(&header, 1), {}));
    const auto id = stored(1).id;
    ASSERT_TRUE(repo.store_body(id, MessageBody{.text = "hello", .html = {}}));

    auto seen = header;
    seen.seen = true;
    ASSERT_TRUE(repo.apply_sync(inbox, {}, std::span(&seen, 1), {}));

    auto body = repo.body(id);
    ASSERT_TRUE(body);
    ASSERT_TRUE(body->has_value());
    EXPECT_EQ((*body)->text, "hello");
}

TEST_F(MailRepositoryTest, ApplySyncChangesNothingWhenItFailsHalfWay) {
    const MessageHeader first[] = {message(1, 100), message(2, 200)};
    const FolderSyncState state{UidValidity{5}, Uid{3}};
    ASSERT_TRUE(repo.apply_sync(inbox, state, first, {}));

    auto bad = message(4, 400);
    bad.to = {"bob@example.com", "evil\n@example.com"};
    const MessageHeader second[] = {message(3, 300), bad, message(5, 500)};
    const Uid removed[] = {Uid{1}};
    auto r = repo.apply_sync(inbox, {UidValidity{5}, Uid{6}}, second, removed);

    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().kind, ErrorKind::InvalidInput);
    EXPECT_THAT(*repo.uids(inbox), ElementsAre(Uid{1}, Uid{2}));
    EXPECT_EQ(repo.sync_state(inbox), state);
    EXPECT_FALSE(db.in_transaction());
}

TEST_F(MailRepositoryTest, ApplySyncToAMissingFolderIsNotFound) {
    const auto header = message(1, 100);
    auto r = repo.apply_sync(FolderId{42}, {}, std::span(&header, 1), {});
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().kind, ErrorKind::NotFound);
}

TEST_F(MailRepositoryTest, SameUidInDifferentFoldersIsDifferentMessages) {
    const auto header = message(1, 100);
    ASSERT_TRUE(repo.apply_sync(inbox, {}, std::span(&header, 1), {}));
    ASSERT_TRUE(repo.apply_sync(other, {}, std::span(&header, 1), {}));

    EXPECT_EQ(repo.message_count(inbox), 1);
    EXPECT_EQ(repo.message_count(other), 1);
    EXPECT_EQ(repo.headers(other, Page{0, 10})->at(0).folder, other);
}

TEST_F(MailRepositoryTest, HeaderRoundTripsEveryField) {
    MessageHeader header{
        .id = {},
        .folder = {},
        .uid = Uid{4'000'000'000},
        .from = "Alice <alice@example.com>",
        .to = {"bob@example.com", "Carol <carol@example.com>", "dave@example.com"},
        .subject = "Zażółć gęślą jaźń",
        .date = std::chrono::sys_seconds{std::chrono::seconds{1'700'000'000}},
        .seen = true,
    };
    ASSERT_TRUE(repo.apply_sync(inbox, {}, std::span(&header, 1), {}));

    const auto read = stored(4'000'000'000);
    EXPECT_EQ(read.folder, inbox);
    EXPECT_EQ(read.from, header.from);
    EXPECT_EQ(read.to, header.to);
    EXPECT_EQ(read.subject, header.subject);
    EXPECT_EQ(read.date, header.date);
    EXPECT_TRUE(read.seen);

    auto by_id = repo.header(read.id);
    ASSERT_TRUE(by_id);
    EXPECT_EQ(by_id->to, header.to);
}

TEST_F(MailRepositoryTest, NoRecipientsRoundTrip) {
    auto header = message(1, 100);
    header.to = {};
    ASSERT_TRUE(repo.apply_sync(inbox, {}, std::span(&header, 1), {}));
    EXPECT_TRUE(stored(1).to.empty());
}

TEST_F(MailRepositoryTest, HeaderOfAMissingMessageIsNotFound) {
    EXPECT_EQ(repo.header(MessageId{42}).error().kind, ErrorKind::NotFound);
}

TEST_F(MailRepositoryTest, FindMessageLooksUpByFolderAndUid) {
    const MessageHeader headers[] = {message(1, 100, "in the inbox")};
    ASSERT_TRUE(repo.apply_sync(inbox, {UidValidity{5}, Uid{2}}, headers, {}));
    const MessageHeader others[] = {message(1, 100, "in the other folder")};
    ASSERT_TRUE(repo.apply_sync(other, {UidValidity{5}, Uid{2}}, others, {}));

    auto found = repo.find_message(inbox, Uid{1});
    auto missing = repo.find_message(inbox, Uid{2});

    ASSERT_TRUE(found);
    ASSERT_TRUE(found->has_value());
    EXPECT_EQ((*found)->subject, "in the inbox");
    EXPECT_EQ((*found)->id, stored(1).id);
    ASSERT_TRUE(missing);
    EXPECT_FALSE(missing->has_value());
}

// == reset_folder ===========================================================

TEST_F(MailRepositoryTest, ResetFolderDeletesMessagesAndSetsTheNewUidValidity) {
    const MessageHeader headers[] = {message(1, 100), message(2, 200)};
    ASSERT_TRUE(repo.apply_sync(inbox, {UidValidity{5}, Uid{3}, 40}, headers, {}));
    ASSERT_TRUE(repo.apply_sync(other, {UidValidity{5}, Uid{3}}, headers, {}));
    const auto id = stored(1).id;
    ASSERT_TRUE(repo.store_body(id, MessageBody{.text = "x", .html = {}}));

    ASSERT_TRUE(repo.reset_folder(inbox, UidValidity{6}));

    EXPECT_EQ(repo.message_count(inbox), 0);
    // The HIGHESTMODSEQ of the old folder means nothing for the new one
    EXPECT_EQ(repo.sync_state(inbox), (FolderSyncState{UidValidity{6}, std::nullopt}));
    EXPECT_FALSE(body_cached(id));
    EXPECT_EQ(repo.message_count(other), 2);  // other folders are untouched
}

TEST_F(MailRepositoryTest, ResetOfAMissingFolderIsNotFound) {
    auto r = repo.reset_folder(FolderId{42}, UidValidity{1});
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().kind, ErrorKind::NotFound);
}

TEST_F(MailRepositoryTest, ResetAndSyncCanShareTheCallersTransaction) {
    const auto old_header = message(1, 100);
    ASSERT_TRUE(repo.apply_sync(inbox, {UidValidity{5}, Uid{2}}, std::span(&old_header, 1), {}));
    {
        auto tx = Transaction::begin(db);
        ASSERT_TRUE(tx);
        ASSERT_TRUE(repo.reset_folder(inbox, UidValidity{6}));
        const auto new_header = message(1, 900);
        ASSERT_TRUE(
            repo.apply_sync(inbox, {UidValidity{6}, Uid{2}}, std::span(&new_header, 1), {}));
        // No commit: both are rolled back
    }
    EXPECT_EQ(repo.sync_state(inbox), (FolderSyncState{UidValidity{5}, Uid{2}}));
    EXPECT_EQ(stored(1).date, old_header.date);
}

// == headers ================================================================

TEST_F(MailRepositoryTest, HeadersAreNewestFirstThenByUidAndPaged) {
    const MessageHeader headers[] = {
        message(1, 300), message(2, 100), message(3, 200), message(4, 300), message(5, 50),
    };
    ASSERT_TRUE(repo.apply_sync(inbox, {}, headers, {}));

    EXPECT_THAT(uid_values(*repo.headers(inbox, Page{0, 10})), ElementsAre(4u, 1u, 3u, 2u, 5u));
    EXPECT_THAT(uid_values(*repo.headers(inbox, Page{0, 2})), ElementsAre(4u, 1u));
    EXPECT_THAT(uid_values(*repo.headers(inbox, Page{2, 2})), ElementsAre(3u, 2u));
    EXPECT_THAT(uid_values(*repo.headers(inbox, Page{4, 2})), ElementsAre(5u));
    EXPECT_TRUE(repo.headers(inbox, Page{5, 2})->empty());
    EXPECT_TRUE(repo.headers(inbox, Page{0, 0})->empty());
    EXPECT_TRUE(repo.headers(FolderId{42}, Page{0, 10})->empty());
}

TEST_F(MailRepositoryTest, UidsAreAscendingAndPerFolder) {
    const MessageHeader headers[] = {message(30, 1), message(10, 3), message(20, 2)};
    ASSERT_TRUE(repo.apply_sync(inbox, {}, headers, {}));

    EXPECT_THAT(*repo.uids(inbox), ElementsAre(Uid{10}, Uid{20}, Uid{30}));
    EXPECT_TRUE(repo.uids(other)->empty());
}

// == Bodies =================================================================

TEST_F(MailRepositoryTest, BodyIsEmptyUntilStoredAndCanBeReplaced) {
    const auto header = message(1, 100);
    ASSERT_TRUE(repo.apply_sync(inbox, {}, std::span(&header, 1), {}));
    const auto id = stored(1).id;

    EXPECT_FALSE(body_cached(id));

    ASSERT_TRUE(repo.store_body(id, MessageBody{.text = "plain", .html = "<p>html</p>"}));
    auto body = repo.body(id);
    ASSERT_TRUE(body);
    ASSERT_TRUE(body->has_value());
    EXPECT_EQ((*body)->text, "plain");
    EXPECT_EQ((*body)->html, "<p>html</p>");

    ASSERT_TRUE(repo.store_body(id, MessageBody{.text = "only text", .html = std::nullopt}));
    body = repo.body(id);
    ASSERT_TRUE(body);
    ASSERT_TRUE(body->has_value());
    EXPECT_EQ((*body)->text, "only text");
    EXPECT_EQ((*body)->html, std::nullopt);
}

TEST_F(MailRepositoryTest, BodyIsDeletedWithItsMessage) {
    const auto header = message(1, 100);
    ASSERT_TRUE(repo.apply_sync(inbox, {}, std::span(&header, 1), {}));
    const auto id = stored(1).id;
    ASSERT_TRUE(repo.store_body(id, MessageBody{.text = "x", .html = {}}));

    const Uid removed[] = {Uid{1}};
    ASSERT_TRUE(repo.apply_sync(inbox, {}, {}, removed));

    EXPECT_FALSE(body_cached(id));
    auto stmt = db.prepare("SELECT count(*) FROM bodies");
    ASSERT_TRUE(stmt);
    ASSERT_EQ(stmt->step(), true);
    EXPECT_EQ(stmt->column_int64(0), 0);
}

TEST_F(MailRepositoryTest, StoreBodyOfAMissingMessageIsNotFound) {
    auto r = repo.store_body(MessageId{42}, MessageBody{.text = "x", .html = {}});
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().kind, ErrorKind::NotFound);
}

// == set_seen ===============================================================

TEST_F(MailRepositoryTest, SetSeenChangesTheFlag) {
    const auto header = message(1, 100);
    ASSERT_TRUE(repo.apply_sync(inbox, {}, std::span(&header, 1), {}));
    const auto id = stored(1).id;

    ASSERT_TRUE(repo.set_seen(id, true));
    EXPECT_TRUE(repo.header(id)->seen);
    ASSERT_TRUE(repo.set_seen(id, true));  // already seen: still fine
    ASSERT_TRUE(repo.set_seen(id, false));
    EXPECT_FALSE(repo.header(id)->seen);

    auto missing = repo.set_seen(MessageId{42}, true);
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().kind, ErrorKind::NotFound);
}

}  // namespace
}  // namespace ec::storage
