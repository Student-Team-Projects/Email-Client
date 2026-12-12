#include "storage/mail_database.hpp"

#include <fstream>
#include <gtest/gtest.h>
#include <sys/stat.h>

#include "storage/account_store.hpp"
#include "storage/migrations.hpp"
#include "support/temp_dir.hpp"

namespace ec::storage {
namespace {

Paths paths_in(const test::TempDir& dir) {
    return Paths{
        .config_dir = dir / "config",
        .data_dir = dir / "data",
        .state_dir = dir / "state",
    };
}

unsigned permissions(const std::filesystem::path& file) {
    struct stat info{};
    if (::stat(file.c_str(), &info) != 0) return 0;
    return info.st_mode & 0777;
}

Account make_account(std::string email) {
    return Account{
        .id = {}, .email = std::move(email), .password = "p", .imap_url = "i", .smtp_url = "s"};
}

std::string query_text(Database& db, std::string_view sql) {
    auto stmt = db.prepare(sql);
    EXPECT_TRUE(stmt);
    EXPECT_EQ(stmt->step(), true);
    return stmt->column_text(0);
}

TEST(MailDatabaseTest, CreatesAMigratedPrivateDatabaseInTheDataDirectory) {
    test::TempDir dir;
    const auto paths = paths_in(dir);

    auto db = open_mail_database(paths);

    ASSERT_TRUE(db) << db.error().message;
    const auto file = dir / "data" / "mail.db";
    EXPECT_EQ(mail_database_file(paths), file);
    EXPECT_TRUE(std::filesystem::exists(file));
    EXPECT_EQ(permissions(file), 0600u);
    EXPECT_EQ(schema_version(*db), latest_schema_version());
}

TEST(MailDatabaseTest, UsesWalAndForeignKeys) {
    test::TempDir dir;
    auto db = open_mail_database(paths_in(dir));
    ASSERT_TRUE(db);

    EXPECT_EQ(query_text(*db, "PRAGMA journal_mode"), "wal");
    EXPECT_EQ(query_text(*db, "PRAGMA foreign_keys"), "1");
    EXPECT_EQ(query_text(*db, "PRAGMA synchronous"), "1");  // NORMAL
}

TEST(MailDatabaseTest, WalFilesArePrivateToo) {
    test::TempDir dir;
    auto db = open_mail_database(paths_in(dir));
    ASSERT_TRUE(db);
    ASSERT_TRUE(AccountStore(*db).add(make_account("alice@example.com")));

    const auto wal = dir / "data" / "mail.db-wal";
    ASSERT_TRUE(std::filesystem::exists(wal));
    EXPECT_EQ(permissions(wal), 0600u);
}

TEST(MailDatabaseTest, MakesAnExistingFilePrivate) {
    test::TempDir dir;
    const auto paths = paths_in(dir);
    std::filesystem::create_directories(paths.data_dir);
    std::ofstream(mail_database_file(paths)).close();
    std::filesystem::permissions(mail_database_file(paths), std::filesystem::perms(0644));

    ASSERT_TRUE(open_mail_database(paths));

    EXPECT_EQ(permissions(mail_database_file(paths)), 0600u);
}

TEST(MailDatabaseTest, KeepsTheDataWhenOpenedAgain) {
    test::TempDir dir;
    {
        auto db = open_mail_database(paths_in(dir));
        ASSERT_TRUE(db);
        ASSERT_TRUE(AccountStore(*db).add(make_account("alice@example.com")));
    }
    auto db = open_mail_database(paths_in(dir));
    ASSERT_TRUE(db);
    EXPECT_TRUE(AccountStore(*db).find_by_email("alice@example.com"));
}

TEST(MailDatabaseTest, WriteOnOneConnectionIsVisibleOnAnother) {
    test::TempDir dir;
    auto writer = open_mail_database(paths_in(dir));
    auto reader = open_mail_database(paths_in(dir));
    ASSERT_TRUE(writer);
    ASSERT_TRUE(reader);
    AccountStore reader_store(*reader);
    EXPECT_TRUE(reader_store.list()->empty());

    ASSERT_TRUE(AccountStore(*writer).add(make_account("alice@example.com")));

    auto accounts = reader_store.list();
    ASSERT_TRUE(accounts);
    ASSERT_EQ(accounts->size(), 1u);
    EXPECT_EQ((*accounts)[0].email, "alice@example.com");
}

TEST(MailDatabaseTest, OpenReadDoesNotBlockAWriterOnAnotherConnection) {
    test::TempDir dir;
    auto writer = open_mail_database(paths_in(dir));
    auto reader = open_mail_database(paths_in(dir));
    ASSERT_TRUE(writer);
    ASSERT_TRUE(reader);
    AccountStore writer_store(*writer);
    ASSERT_TRUE(writer_store.add(make_account("alice@example.com")));

    // A read in progress (a statement stepped but not finished) holds a snapshot
    auto read = reader->prepare("SELECT email FROM accounts");
    ASSERT_TRUE(read);
    ASSERT_EQ(read->step(), true);

    // Without WAL this would wait for the busy timeout and fail
    EXPECT_TRUE(writer_store.add(make_account("bob@example.com")));

    // The reader still sees its snapshot, and the new row once it reads again
    EXPECT_EQ(read->step(), false);
    read->reset();
    EXPECT_EQ(AccountStore(*reader).list()->size(), 2u);
}

}  // namespace
}  // namespace ec::storage
