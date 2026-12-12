#include "logging/log.hpp"

#include <fstream>
#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "support/fake_env.hpp"
#include "support/temp_dir.hpp"

namespace ec::log {
namespace {

using ::testing::ElementsAre;
using ::testing::HasSubstr;
// POSIX extended regexes on Linux: [0-9], not \d
using ::testing::MatchesRegex;

std::vector<std::string> read_lines(const std::filesystem::path& file) {
    std::ifstream in(file);
    std::vector<std::string> lines;
    for (std::string line; std::getline(in, line);) {
        lines.push_back(line);
    }
    return lines;
}

// The logger is global, so every test starts from and leaves it shut down
class LogTest : public ::testing::Test {
protected:
    void SetUp() override { shutdown(); }
    void TearDown() override { shutdown(); }

    test::TempDir tmp;
    std::filesystem::path file = tmp / "test.log";
};

TEST_F(LogTest, WritesNothingBeforeInit) {
    error("lost");

    EXPECT_FALSE(std::filesystem::exists(file));
}

TEST_F(LogTest, WritesNothingAndCreatesNoFileWhenTheLevelIsOff) {
    ASSERT_TRUE(init(file, Level::Off).has_value());

    error("lost");

    EXPECT_FALSE(std::filesystem::exists(file));
}

TEST_F(LogTest, DropsMessagesBelowTheMinimumLevel) {
    ASSERT_TRUE(init(file, Level::Warn).has_value());

    debug("d");
    info("i");
    warn("w");
    error("e");

    const auto lines = read_lines(file);
    ASSERT_EQ(lines.size(), 2u);
    EXPECT_THAT(lines[0], HasSubstr("WARN"));
    EXPECT_THAT(lines[1], HasSubstr("ERROR"));
}

TEST_F(LogTest, WritesTimestampLevelThreadIdAndFormattedMessageOnOneLine) {
    ASSERT_TRUE(init(file, Level::Debug).has_value());

    info("synced {} messages in {}", 3, "INBOX");

    EXPECT_THAT(
        read_lines(file),
        ElementsAre(MatchesRegex(
            R"([0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}\.[0-9]{3}Z INFO  \[[0-9]+\] )"
            R"(synced 3 messages in INBOX)")));
}

TEST_F(LogTest, EscapesNewlinesSoEachMessageStaysOneLine) {
    ASSERT_TRUE(init(file, Level::Debug).has_value());

    error("first\nsecond");

    const auto lines = read_lines(file);
    ASSERT_EQ(lines.size(), 1u);
    EXPECT_THAT(lines[0], HasSubstr(R"(first\nsecond)"));
}

TEST_F(LogTest, AppendsToAnExistingFile) {
    ASSERT_TRUE(init(file, Level::Debug).has_value());
    info("first run");
    ASSERT_TRUE(init(file, Level::Debug).has_value());
    info("second run");

    const auto lines = read_lines(file);
    ASSERT_EQ(lines.size(), 2u);
    EXPECT_THAT(lines[0], HasSubstr("first run"));
    EXPECT_THAT(lines[1], HasSubstr("second run"));
}

TEST_F(LogTest, InitReportsAStorageErrorWhenTheFileCannotBeOpened) {
    const auto result = init(tmp / "missing_dir/test.log", Level::Debug);

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().kind, ErrorKind::Storage);
}

TEST_F(LogTest, ConcurrentWritesFromManyThreadsDoNotInterleaveLines) {
    ASSERT_TRUE(init(file, Level::Debug).has_value());
    constexpr int thread_count = 8;
    constexpr int lines_per_thread = 200;
    // Long enough that an unsynchronized write would likely be split
    const std::string padding(200, 'x');

    std::vector<std::thread> threads;
    for (int t = 0; t < thread_count; ++t) {
        threads.emplace_back([t, &padding] {
            for (int i = 0; i < lines_per_thread; ++i) {
                info("thread={} line={} {}", t, i, padding);
            }
        });
    }
    for (auto& thread : threads) {
        thread.join();
    }

    const auto lines = read_lines(file);
    ASSERT_EQ(lines.size(), static_cast<size_t>(thread_count * lines_per_thread));
    std::set<std::string> seen;
    for (const auto& line : lines) {
        ASSERT_THAT(line, MatchesRegex(R"(.*INFO  \[[0-9]+\] thread=[0-9]+ line=[0-9]+ x{200})"));
        seen.insert(line.substr(line.find("thread=")));
    }
    EXPECT_EQ(seen.size(), lines.size()) << "every message should appear exactly once";
}

TEST(LogLevelTest, ParseLevelAcceptsKnownNamesInAnyCase) {
    EXPECT_EQ(parse_level("debug"), Level::Debug);
    EXPECT_EQ(parse_level("INFO"), Level::Info);
    EXPECT_EQ(parse_level("Warn"), Level::Warn);
    EXPECT_EQ(parse_level("warning"), Level::Warn);
    EXPECT_EQ(parse_level("error"), Level::Error);
    EXPECT_EQ(parse_level("off"), Level::Off);
    EXPECT_EQ(parse_level("verbose"), std::nullopt);
    EXPECT_EQ(parse_level(""), std::nullopt);
}

TEST(LogLevelTest, LevelFromEnvironmentReadsEmailClientLog) {
    EXPECT_EQ(level_from_environment(test::fake_env({{"EMAIL_CLIENT_LOG", "debug"}})),
              Level::Debug);
    EXPECT_EQ(level_from_environment(test::fake_env({{"EMAIL_CLIENT_LOG", "off"}})), Level::Off);
}

TEST(LogLevelTest, LevelFromEnvironmentUsesTheDefaultWhenUnsetOrInvalid) {
    EXPECT_EQ(level_from_environment(test::fake_env({})), default_level);
    EXPECT_EQ(level_from_environment(test::fake_env({{"EMAIL_CLIENT_LOG", "loud"}})),
              default_level);
}

}  // namespace
}  // namespace ec::log
