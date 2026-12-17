#include "service/mail_service.hpp"

#include <algorithm>
#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <memory>
#include <stdexcept>
#include <string>

#include "storage/account_store.hpp"
#include "support/fake_imap.hpp"
#include "support/test_database.hpp"

namespace ec::service {
namespace {

using ::testing::ElementsAre;
using ::testing::IsEmpty;

Account alice() {
    return Account{.id = {},
                   .email = "alice@example.com",
                   .password = "secret",
                   .imap_url = "imaps://imap.example.com",
                   .smtp_url = "smtps://smtp.example.com"};
}

MessageHeader message(std::uint32_t uid, std::string subject = "subject") {
    return MessageHeader{.id = {},
                         .folder = {},
                         .uid = Uid{uid},
                         .from = "bob@example.com",
                         .to = {"alice@example.com"},
                         .subject = std::move(subject),
                         .date = std::chrono::sys_seconds{std::chrono::seconds{1'700'000'000 + uid}},
                         .seen = false};
}

class MailServiceTest : public ::testing::Test {
protected:
    MailServiceTest() {
        server.add_folder("INBOX", SpecialUse::Inbox);
        server.add_folder("Sent", SpecialUse::Sent);
        service = std::make_unique<MailService>(
            test::migrated_database(), [this](const Account& account) {
                connections.push_back(account);
                if (connect_error) return Result<std::unique_ptr<net::ImapSession>>(
                    std::unexpected(*connect_error));
                return Result<std::unique_ptr<net::ImapSession>>(
                    std::make_unique<test::FakeImapSession>(server));
            });
    }

    // The cached inbox message with this UID
    MessageHeader cached(std::uint32_t uid) {
        auto found = service->find_message(FolderPath{"INBOX"}, Uid{uid});
        if (!found || !*found) throw std::runtime_error("not cached");
        return **found;
    }

    void use_and_sync() {
        if (!service->use_account(alice())) throw std::runtime_error("use_account failed");
        auto report = service->sync();
        if (!report) throw std::runtime_error(report.error().message);
    }

    test::FakeImap server;
    std::vector<Account> connections;  // the accounts each connection was opened for
    std::optional<Error> connect_error;
    std::unique_ptr<MailService> service;
};

TEST_F(MailServiceTest, CallsWithoutAnAccountAreInvalidInput) {
    EXPECT_EQ(service->sync().error().kind, ErrorKind::InvalidInput);
    EXPECT_EQ(service->folders().error().kind, ErrorKind::InvalidInput);
}

TEST_F(MailServiceTest, UseAccountAddsTheAccountOnceAndUpdatesItsServers) {
    auto first = service->use_account(alice());
    auto changed = alice();
    changed.email = "ALICE@example.com";
    changed.imap_url = "imaps://new.example.com";
    auto second = service->use_account(changed);

    ASSERT_TRUE(first);
    ASSERT_TRUE(second);
    EXPECT_EQ(*first, *second);
    ASSERT_TRUE(service->sync());
    ASSERT_EQ(connections.size(), 1u);
    // Connected with the password given, to the new server
    EXPECT_EQ(connections[0].password, "secret");
    EXPECT_EQ(connections[0].imap_url, "imaps://new.example.com");
}

TEST_F(MailServiceTest, SyncPassesTheProgressOn) {
    server.put("INBOX", message(1, "hello"));
    ASSERT_TRUE(service->use_account(alice()));

    std::vector<sync::SyncProgress> reports;
    ASSERT_TRUE(service->sync({}, [&](const sync::SyncProgress& p) { reports.push_back(p); }));

    // The new message of the INBOX was reported as stored
    EXPECT_TRUE(std::ranges::any_of(reports, [](const sync::SyncProgress& p) {
        return p.folder == FolderPath{"INBOX"} && p.fetched == 1 && p.to_fetch == 1;
    }));
}

TEST_F(MailServiceTest, SyncFillsTheCache) {
    server.put("INBOX", message(1, "hello"));
    server.put("INBOX", message(2, "again"));

    use_and_sync();

    auto folders = service->folders();
    ASSERT_TRUE(folders);
    ASSERT_EQ(folders->size(), 2u);
    EXPECT_EQ((*folders)[0].path, FolderPath{"INBOX"});
    auto headers = service->headers((*folders)[0].id);
    ASSERT_TRUE(headers);
    ASSERT_EQ(headers->size(), 2u);
    EXPECT_EQ((*headers)[0].subject, "again");  // newest first
}

TEST_F(MailServiceTest, FindMessageOfAnUnknownFolderOrUidIsEmpty) {
    server.put("INBOX", message(1));
    use_and_sync();

    auto unknown_folder = service->find_message(FolderPath{"Nope"}, Uid{1});
    auto unknown_uid = service->find_message(FolderPath{"INBOX"}, Uid{9});

    ASSERT_TRUE(unknown_folder);
    EXPECT_FALSE(unknown_folder->has_value());
    ASSERT_TRUE(unknown_uid);
    EXPECT_FALSE(unknown_uid->has_value());
}

TEST_F(MailServiceTest, BodyIsDownloadedOnceThenServedFromTheCache) {
    server.put("INBOX", message(1));
    server.folder("INBOX").bodies[1] = MessageBody{.text = "plain", .html = "<p>html</p>"};
    use_and_sync();
    const auto header = cached(1);

    auto first = service->body(header);
    connect_error = Error{ErrorKind::Network, "offline"};
    server.fail_next_call = Error{ErrorKind::Network, "offline"};
    auto second = service->body(header);

    ASSERT_TRUE(first) << first.error().message;
    EXPECT_EQ(first->text, "plain");
    EXPECT_EQ(first->html, "<p>html</p>");
    ASSERT_TRUE(second) << second.error().message;
    EXPECT_EQ(second->html, "<p>html</p>");
    EXPECT_THAT(server.body_fetches, ElementsAre(1));
}

TEST_F(MailServiceTest, BodiesFromTheSameFolderOpenItOnce) {
    server.put("INBOX", message(1));
    server.put("INBOX", message(2));
    server.add_folder("Archive");
    server.put("Archive", message(3));
    use_and_sync();
    const auto inbox1 = cached(1);
    const auto inbox2 = cached(2);
    auto archived = service->find_message(FolderPath{"Archive"}, Uid{3});
    ASSERT_TRUE(archived && *archived);
    server.opened.clear();

    ASSERT_TRUE(service->body(inbox1));
    ASSERT_TRUE(service->body(inbox2));
    ASSERT_TRUE(service->body(**archived));
    ASSERT_TRUE(service->body(cached(1)));  // from the cache: no server call

    EXPECT_THAT(server.opened, ElementsAre("INBOX", "Archive"));
    EXPECT_THAT(server.body_fetches, ElementsAre(1, 2, 3));
}

TEST_F(MailServiceTest, OpensTheFolderAgainForABodyAfterASync) {
    server.put("INBOX", message(1));
    server.put("INBOX", message(2));
    use_and_sync();
    ASSERT_TRUE(service->body(cached(1)));
    ASSERT_TRUE(service->sync());
    server.opened.clear();

    ASSERT_TRUE(service->body(cached(2)));

    EXPECT_THAT(server.opened, ElementsAre("INBOX"));
}

TEST_F(MailServiceTest, OpensTheFolderAgainAfterAFailedBodyFetch) {
    server.put("INBOX", message(1));
    server.put("INBOX", message(2));
    use_and_sync();
    ASSERT_TRUE(service->body(cached(1)));
    server.opened.clear();
    server.fail_next_call = Error{ErrorKind::Network, "connection closed by the server"};

    auto body = service->body(cached(2));

    ASSERT_TRUE(body) << body.error().message;
    EXPECT_THAT(server.opened, ElementsAre("INBOX"));
    EXPECT_EQ(connections.size(), 2u);
}

TEST_F(MailServiceTest, BodyOfAMessageDeletedOnTheServerIsNotFound) {
    server.put("INBOX", message(1));
    use_and_sync();
    const auto header = cached(1);
    server.folder("INBOX").messages.erase(1);

    auto body = service->body(header);

    ASSERT_FALSE(body);
    EXPECT_EQ(body.error().kind, ErrorKind::NotFound);
}

TEST_F(MailServiceTest, KeepsOneConnectionForTheFollowingOperations) {
    server.put("INBOX", message(1));
    use_and_sync();

    ASSERT_TRUE(service->body(cached(1)));
    ASSERT_TRUE(service->sync());

    EXPECT_EQ(connections.size(), 1u);
}

TEST_F(MailServiceTest, ConnectsAgainWhenTheConnectionBroke) {
    server.put("INBOX", message(1));
    use_and_sync();
    server.fail_next_call = Error{ErrorKind::Network, "connection closed by the server"};

    auto body = service->body(cached(1));

    ASSERT_TRUE(body) << body.error().message;
    EXPECT_EQ(connections.size(), 2u);
}

TEST_F(MailServiceTest, ReportsAFailedLogin) {
    ASSERT_TRUE(service->use_account(alice()));
    connect_error = Error{ErrorKind::Auth, "wrong password"};

    auto report = service->sync();

    ASSERT_FALSE(report);
    EXPECT_EQ(report.error().kind, ErrorKind::Auth);
    // Only one attempt: trying again would not help
    EXPECT_EQ(connections.size(), 1u);
}

TEST_F(MailServiceTest, RemoveAccountDeletesItsCachedMail) {
    server.put("INBOX", message(1));
    use_and_sync();

    ASSERT_TRUE(service->remove_account("alice@example.com"));

    // It is no longer in use, and coming back starts with an empty cache
    auto without_account = service->folders();
    ASSERT_FALSE(without_account);
    EXPECT_EQ(without_account.error().kind, ErrorKind::InvalidInput);
    ASSERT_TRUE(service->use_account(alice()));
    auto folders = service->folders();
    ASSERT_TRUE(folders);
    EXPECT_TRUE(folders->empty());
}

TEST_F(MailServiceTest, RemovingAnUnknownAccountIsFine) {
    EXPECT_TRUE(service->remove_account("nobody@example.com"));
}

TEST_F(MailServiceTest, SwitchingAccountsOpensANewConnection) {
    use_and_sync();
    auto bob = alice();
    bob.email = "bob@example.com";

    ASSERT_TRUE(service->use_account(bob));
    ASSERT_TRUE(service->sync());

    ASSERT_EQ(connections.size(), 2u);
    EXPECT_EQ(connections[1].email, "bob@example.com");
}

}  // namespace
}  // namespace ec::service
