// Tests against the local GreenMail server (dev/mail-server.sh up). Skipped
// when it is not running, so they never fail a machine without it (e.g. CI).
//
//   dev/mail-server.sh up
//   ctest --test-dir build/tests -L integration --output-on-failure

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <vector>
#include <vmime/vmime.hpp>

#include "net/imap_session.hpp"
#include "net/vmime_support.hpp"
#include "service/mail_service.hpp"
#include "storage/account_store.hpp"
#include "support/test_database.hpp"
#include "sync/mail_sync.hpp"

namespace ec::net {
namespace {

using ::testing::Contains;

const std::string ca_file = std::string(EC_SOURCE_DIR) + "/dev/.certs/ca.pem";

// Trusts the dev CA, like dev/mail-server.sh run
std::optional<std::string> dev_env(std::string_view name) {
    if (name == "SSL_CERT_FILE") return ca_file;
    return std::nullopt;
}

// Only the system CAs, which do not include the dev CA
std::optional<std::string> no_env(std::string_view) { return std::nullopt; }

Account alice(std::string password = "alice") {
    return Account{.id = {},
                   .email = "alice@localhost",
                   .password = std::move(password),
                   .imap_url = "imaps://localhost:3993",
                   .smtp_url = "smtps://localhost:3465"};
}

std::string unique_subject() {
    std::random_device random;
    return "integration test " + std::to_string(random());
}

// Sends a message from bob to alice over SMTP
void send_to_alice(const std::string& subject) {
    auto session = vmime::net::session::create();
    auto transport = session->getTransport(vmime::utility::url("smtps://localhost:3465"));
    auto tls = detail::require_tls(transport, dev_env);
    ASSERT_TRUE(tls) << tls.error().message;
    transport->setProperty("options.need-authentication", true);
    transport->setProperty("auth.username", "bob@localhost");
    transport->setProperty("auth.password", "bob");
    transport->connect();

    vmime::messageBuilder builder;
    builder.setSubject(vmime::text(subject));
    builder.setExpeditor(vmime::mailbox(vmime::text("Bob"), vmime::emailAddress("bob@localhost")));
    builder.getRecipients().appendAddress(
        vmime::make_shared<vmime::mailbox>(vmime::emailAddress("alice@localhost")));
    builder.getTextPart()->setText(vmime::make_shared<vmime::stringContentHandler>("Hello!"));
    transport->send(builder.construct());
    transport->disconnect();
}

class ImapSessionIntegrationTest : public ::testing::Test {
protected:
    void SetUp() override {
        // dev/mail-server.sh up creates the CA; without it the server was never started here
        if (!std::filesystem::exists(ca_file)) {
            GTEST_SKIP() << "the dev mail server was never started (dev/mail-server.sh up): no "
                         << ca_file;
        }
        auto session = connect_imap(alice(), dev_env);
        if (!session && session.error().kind == ErrorKind::Network) {
            GTEST_SKIP() << "the dev mail server is not running (dev/mail-server.sh up): "
                         << session.error().message;
        }
        ASSERT_TRUE(session) << session.error().message;
        imap = std::move(*session);
    }

    // The INBOX message with this subject, waiting a little for the delivery
    std::optional<MessageHeader> find_in_inbox(const std::string& subject) {
        for (int attempt = 0; attempt < 50; ++attempt) {
            auto status = imap->open_folder(FolderPath{"INBOX"});
            EXPECT_TRUE(status) << status.error().message;
            if (!status) return std::nullopt;
            auto messages = imap->list_messages();
            EXPECT_TRUE(messages) << messages.error().message;
            if (!messages) return std::nullopt;
            std::vector<Uid> uids;
            for (const auto& m : *messages) uids.push_back(m.uid);
            auto headers = imap->fetch_headers(uids);
            EXPECT_TRUE(headers) << headers.error().message;
            if (!headers) return std::nullopt;
            for (const auto& h : *headers) {
                if (h.subject == subject) return h;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        return std::nullopt;
    }

    std::unique_ptr<ImapSession> imap;
};

TEST_F(ImapSessionIntegrationTest, WrongPasswordIsAnAuthError) {
    auto session = connect_imap(alice("wrong"), dev_env);

    ASSERT_FALSE(session);
    EXPECT_EQ(session.error().kind, ErrorKind::Auth);
}

TEST_F(ImapSessionIntegrationTest, UntrustedCertificateIsATlsError) {
    auto session = connect_imap(alice(), no_env);

    ASSERT_FALSE(session);
    EXPECT_EQ(session.error().kind, ErrorKind::Tls);
}

TEST_F(ImapSessionIntegrationTest, ListsTheInboxAsSelectable) {
    auto folders = imap->list_folders();

    ASSERT_TRUE(folders) << folders.error().message;
    EXPECT_THAT(*folders, Contains(RemoteFolder{.path = {"INBOX"},
                                                .display_name = "INBOX",
                                                .special_use = SpecialUse::Inbox,
                                                .selectable = true}));
}

TEST_F(ImapSessionIntegrationTest, OpeningAMissingFolderIsNotFound) {
    auto status = imap->open_folder(FolderPath{"No such folder"});

    ASSERT_FALSE(status);
    EXPECT_EQ(status.error().kind, ErrorKind::NotFound);
}

TEST_F(ImapSessionIntegrationTest, DeliveredMessageHasItsEnvelope) {
    const auto subject = unique_subject();
    const auto sent_at = std::chrono::system_clock::now();
    send_to_alice(subject);

    auto header = find_in_inbox(subject);

    ASSERT_TRUE(header) << "the message did not arrive";
    EXPECT_EQ(header->from, "Bob <bob@localhost>");
    EXPECT_THAT(header->to, Contains("alice@localhost"));
    EXPECT_FALSE(header->seen);
    EXPECT_LT(std::chrono::abs(header->date - std::chrono::floor<std::chrono::seconds>(sent_at)),
              std::chrono::minutes{5});
}

TEST_F(ImapSessionIntegrationTest, FetchSkipsUidsNoLongerOnTheServer) {
    const auto subject = unique_subject();
    send_to_alice(subject);
    auto header = find_in_inbox(subject);
    ASSERT_TRUE(header);

    auto headers = imap->fetch_headers(std::vector<Uid>{header->uid, Uid{4'000'000'000}});

    ASSERT_TRUE(headers) << headers.error().message;
    ASSERT_EQ(headers->size(), 1u);
    EXPECT_EQ((*headers)[0].uid, header->uid);
}

TEST_F(ImapSessionIntegrationTest, FetchBodyReturnsTheText) {
    const auto subject = unique_subject();
    send_to_alice(subject);
    auto header = find_in_inbox(subject);
    ASSERT_TRUE(header);

    auto body = imap->fetch_body(header->uid);

    ASSERT_TRUE(body) << body.error().message;
    ASSERT_TRUE(body->has_value());
    EXPECT_THAT((*body)->text, ::testing::HasSubstr("Hello!"));
    EXPECT_EQ((*body)->html, std::nullopt);
}

TEST_F(ImapSessionIntegrationTest, FetchBodyOfAMissingMessageIsEmpty) {
    ASSERT_TRUE(imap->open_folder(FolderPath{"INBOX"}));

    auto body = imap->fetch_body(Uid{4'000'000'000});

    ASSERT_TRUE(body) << body.error().message;
    EXPECT_FALSE(body->has_value());
}

TEST_F(ImapSessionIntegrationTest, MailServiceShowsADeliveredMessageWithItsBody) {
    const auto subject = unique_subject();
    send_to_alice(subject);
    ASSERT_TRUE(find_in_inbox(subject));
    service::MailService mail(test::migrated_database(),
                              [](const Account& account) { return connect_imap(account, dev_env); });
    ASSERT_TRUE(mail.use_account(alice()));

    auto report = mail.sync();

    ASSERT_TRUE(report) << report.error().message;
    auto folders = mail.folders();
    ASSERT_TRUE(folders);
    ASSERT_FALSE(folders->empty());
    auto headers = mail.headers((*folders)[0].id);
    ASSERT_TRUE(headers);
    auto it = std::ranges::find(*headers, subject, &MessageHeader::subject);
    ASSERT_NE(it, headers->end());
    auto body = mail.body(*it);
    ASSERT_TRUE(body) << body.error().message;
    EXPECT_THAT(body->text, ::testing::HasSubstr("Hello!"));
}

TEST_F(ImapSessionIntegrationTest, MailSyncStoresTheServersMessages) {
    const auto subject = unique_subject();
    send_to_alice(subject);
    ASSERT_TRUE(find_in_inbox(subject));

    auto db = test::migrated_database();
    auto account = storage::AccountStore(db).add(alice());
    ASSERT_TRUE(account) << account.error().message;
    storage::MailRepository repo(db);
    sync::MailSync sync(repo, *imap);

    auto report = sync.sync_account(account->id);
    ASSERT_TRUE(report) << report.error().message;
    auto again = sync.sync_account(account->id);
    ASSERT_TRUE(again) << again.error().message;

    auto folders = repo.folders(account->id);
    ASSERT_TRUE(folders);
    ASSERT_FALSE(folders->empty());
    EXPECT_EQ((*folders)[0].special_use, SpecialUse::Inbox);
    auto headers = repo.headers((*folders)[0].id, storage::Page{0, 10'000});
    ASSERT_TRUE(headers);
    EXPECT_THAT(*headers, Contains(::testing::Field(&MessageHeader::subject, subject)));
    // Nothing changed in between: the second sync transferred no envelopes
    ASSERT_FALSE(again->synced.empty());
    EXPECT_EQ(again->synced[0].added, 0u);
}

}  // namespace
}  // namespace ec::net
