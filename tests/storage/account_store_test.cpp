#include "storage/account_store.hpp"

#include <gtest/gtest.h>

#include "storage/mail_repository.hpp"
#include "support/test_database.hpp"

namespace ec::storage {
namespace {

Account make_account(std::string email) {
    return Account{
        .id = {},
        .email = std::move(email),
        .password = "secret",
        .imap_url = "imaps://imap.example.com:993",
        .smtp_url = "smtps://smtp.example.com:465",
    };
}

// Everything but the password, which is not stored
void expect_same(const Account& a, const Account& b) {
    EXPECT_EQ(a.id, b.id);
    EXPECT_EQ(a.email, b.email);
    EXPECT_EQ(a.imap_url, b.imap_url);
    EXPECT_EQ(a.smtp_url, b.smtp_url);
}

class AccountStoreTest : public ::testing::Test {
protected:
    Database db = test::migrated_database();
    AccountStore store{db};
};

TEST_F(AccountStoreTest, DoesNotStoreThePassword) {
    auto alice = store.add(make_account("alice@example.com"));
    ASSERT_TRUE(alice);

    auto found = store.find(alice->id);

    ASSERT_TRUE(found);
    EXPECT_EQ(found->password, "");
    auto columns = db.prepare("SELECT count(*) FROM pragma_table_info('accounts') "
                              "WHERE name = 'password'");
    ASSERT_TRUE(columns);
    ASSERT_EQ(columns->step(), true);
    EXPECT_EQ(columns->column_int64(0), 0);
}

TEST_F(AccountStoreTest, AddAssignsIdsAndListReturnsAccountsInOrder) {
    auto alice = store.add(make_account("alice@example.com"));
    auto bob = store.add(make_account("bob@example.com"));
    ASSERT_TRUE(alice);
    ASSERT_TRUE(bob);
    EXPECT_NE(alice->id, bob->id);

    auto accounts = store.list();
    ASSERT_TRUE(accounts);
    ASSERT_EQ(accounts->size(), 2u);
    expect_same((*accounts)[0], *alice);
    expect_same((*accounts)[1], *bob);
}

TEST_F(AccountStoreTest, ListIsEmptyWithoutAccounts) {
    auto accounts = store.list();
    ASSERT_TRUE(accounts);
    EXPECT_TRUE(accounts->empty());
}

TEST_F(AccountStoreTest, FindsAccountsByIdAndByEmail) {
    auto alice = store.add(make_account("alice@example.com"));
    ASSERT_TRUE(alice);

    auto by_id = store.find(alice->id);
    ASSERT_TRUE(by_id);
    expect_same(*by_id, *alice);

    auto by_email = store.find_by_email("Alice@Example.com");
    ASSERT_TRUE(by_email);
    expect_same(*by_email, *alice);
}

TEST_F(AccountStoreTest, FindReportsMissingAccountsAsNotFound) {
    auto by_id = store.find(AccountId{42});
    ASSERT_FALSE(by_id);
    EXPECT_EQ(by_id.error().kind, ErrorKind::NotFound);

    auto by_email = store.find_by_email("nobody@example.com");
    ASSERT_FALSE(by_email);
    EXPECT_EQ(by_email.error().kind, ErrorKind::NotFound);
}

TEST_F(AccountStoreTest, AddRejectsADuplicateEmailIgnoringCase) {
    ASSERT_TRUE(store.add(make_account("alice@example.com")));

    auto duplicate = store.add(make_account("ALICE@example.com"));

    ASSERT_FALSE(duplicate);
    EXPECT_EQ(duplicate.error().kind, ErrorKind::InvalidInput);
    EXPECT_EQ(store.list()->size(), 1u);
}

TEST_F(AccountStoreTest, UpdateChangesEveryFieldButTheId) {
    auto alice = store.add(make_account("alice@example.com"));
    ASSERT_TRUE(alice);
    Account changed{
        .id = alice->id,
        .email = "alice@new.example.com",
        .password = "new secret",
        .imap_url = "imaps://imap.new.example.com:993",
        .smtp_url = "smtps://smtp.new.example.com:465",
    };

    ASSERT_TRUE(store.update(changed));

    auto found = store.find(alice->id);
    ASSERT_TRUE(found);
    expect_same(*found, changed);
}

TEST_F(AccountStoreTest, UpdateReportsMissingAccountsAndDuplicateEmails) {
    ASSERT_TRUE(store.add(make_account("alice@example.com")));
    auto bob = store.add(make_account("bob@example.com"));
    ASSERT_TRUE(bob);

    auto missing = make_account("carol@example.com");
    missing.id = AccountId{42};
    auto r = store.update(missing);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().kind, ErrorKind::NotFound);

    auto clash = *bob;
    clash.email = "alice@example.com";
    r = store.update(clash);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().kind, ErrorKind::InvalidInput);
    EXPECT_EQ(store.find(bob->id)->email, "bob@example.com");
}

TEST_F(AccountStoreTest, RemoveDeletesTheAccount) {
    auto alice = store.add(make_account("alice@example.com"));
    ASSERT_TRUE(alice);

    ASSERT_TRUE(store.remove(alice->id));

    EXPECT_EQ(store.find(alice->id).error().kind, ErrorKind::NotFound);
    auto again = store.remove(alice->id);
    ASSERT_FALSE(again);
    EXPECT_EQ(again.error().kind, ErrorKind::NotFound);
}

TEST_F(AccountStoreTest, RemoveDeletesTheFoldersMessagesAndBodiesOfTheAccount) {
    auto alice = store.add(make_account("alice@example.com"));
    auto bob = store.add(make_account("bob@example.com"));
    ASSERT_TRUE(alice);
    ASSERT_TRUE(bob);
    MailRepository mail(db);
    const FolderInfo inbox{
        .id = {}, .path = {"INBOX"}, .display_name = "Inbox", .special_use = SpecialUse::Inbox};
    auto alice_folders = mail.replace_folders(alice->id, std::span(&inbox, 1));
    auto bob_folders = mail.replace_folders(bob->id, std::span(&inbox, 1));
    ASSERT_TRUE(alice_folders);
    ASSERT_TRUE(bob_folders);
    MessageHeader header;
    header.uid = Uid{1};
    header.from = "x@example.com";
    for (const auto& folders : {*alice_folders, *bob_folders}) {
        ASSERT_TRUE(mail.apply_sync(folders[0].id, {}, std::span(&header, 1), {}));
        auto stored = mail.headers(folders[0].id, Page{0, 10});
        ASSERT_TRUE(stored);
        ASSERT_EQ(stored->size(), 1u);
        ASSERT_TRUE(mail.store_body((*stored)[0].id, MessageBody{.text = "hello", .html = {}}));
    }

    ASSERT_TRUE(store.remove(alice->id));

    auto count = [&](std::string_view table) {
        auto stmt = db.prepare(std::format("SELECT count(*) FROM {}", table));
        EXPECT_TRUE(stmt);
        EXPECT_EQ(stmt->step(), true);
        return stmt->column_int64(0);
    };
    EXPECT_EQ(count("folders"), 1);
    EXPECT_EQ(count("messages"), 1);
    EXPECT_EQ(count("bodies"), 1);
    EXPECT_EQ(mail.folders(alice->id)->size(), 0u);
    EXPECT_EQ(mail.message_count((*bob_folders)[0].id), 1);
}

}  // namespace
}  // namespace ec::storage
