#include "core/paths.hpp"

#include <fstream>
#include <gtest/gtest.h>

#include "support/fake_env.hpp"
#include "support/temp_dir.hpp"

namespace ec {
namespace {

using test::fake_env;

TEST(PathsTest, UsesXdgDirectoriesWhenTheyAreSet) {
    const auto paths = Paths::from_environment(fake_env({
        {"HOME", "/home/user"},
        {"XDG_CONFIG_HOME", "/xdg/config"},
        {"XDG_DATA_HOME", "/xdg/data"},
        {"XDG_STATE_HOME", "/xdg/state"},
    }));

    EXPECT_EQ(paths.config_dir, "/xdg/config/email_client");
    EXPECT_EQ(paths.data_dir, "/xdg/data/email_client");
    EXPECT_EQ(paths.state_dir, "/xdg/state/email_client");
}

TEST(PathsTest, FallsBackToHomeWhenXdgDirectoriesAreNotSet) {
    const auto paths = Paths::from_environment(fake_env({{"HOME", "/home/user"}}));

    EXPECT_EQ(paths.config_dir, "/home/user/.config/email_client");
    EXPECT_EQ(paths.data_dir, "/home/user/.local/share/email_client");
    EXPECT_EQ(paths.state_dir, "/home/user/.local/state/email_client");
}

TEST(PathsTest, IgnoresEmptyAndRelativeXdgDirectories) {
    const auto paths = Paths::from_environment(fake_env({
        {"HOME", "/home/user"},
        {"XDG_CONFIG_HOME", ""},
        {"XDG_DATA_HOME", "relative/data"},
    }));

    EXPECT_EQ(paths.config_dir, "/home/user/.config/email_client");
    EXPECT_EQ(paths.data_dir, "/home/user/.local/share/email_client");
}

TEST(PathsTest, UsesTheCurrentDirectoryWhenNeitherXdgNorHomeIsSet) {
    const auto paths = Paths::from_environment(fake_env({}));

    const auto expected = std::filesystem::current_path() / ".email_client";
    EXPECT_EQ(paths.config_dir, expected);
    EXPECT_EQ(paths.data_dir, expected);
    EXPECT_EQ(paths.state_dir, expected);
}

TEST(PathsTest, EnsureExistCreatesAllDirectories) {
    const test::TempDir tmp;
    const Paths paths{
        .config_dir = tmp / "config/email_client",
        .data_dir = tmp / "data/email_client",
        .state_dir = tmp / "state/email_client",
    };

    ASSERT_TRUE(paths.ensure_exist().has_value());

    EXPECT_TRUE(std::filesystem::is_directory(paths.config_dir));
    EXPECT_TRUE(std::filesystem::is_directory(paths.data_dir));
    EXPECT_TRUE(std::filesystem::is_directory(paths.state_dir));
    EXPECT_TRUE(paths.ensure_exist().has_value()) << "should succeed when the directories exist";
}

TEST(PathsTest, EnsureExistReportsAStorageErrorWhenADirectoryCannotBeCreated) {
    const test::TempDir tmp;
    // A regular file where a parent directory should be
    {
        std::ofstream(tmp / "file") << "x";
    }
    const Paths paths{
        .config_dir = tmp / "file/config",
        .data_dir = tmp / "data",
        .state_dir = tmp / "state",
    };

    const auto result = paths.ensure_exist();

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().kind, ErrorKind::Storage);
}

}  // namespace
}  // namespace ec
