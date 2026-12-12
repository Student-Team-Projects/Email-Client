#include "core/error.hpp"

#include <gtest/gtest.h>

namespace ec {
namespace {

Result<int> parse_positive(int value) {
    if (value <= 0) {
        return fail(ErrorKind::InvalidInput, "not positive");
    }
    return value;
}

TEST(ErrorTest, FailCreatesAnErrorResultWithKindAndMessage) {
    const Result<int> result = parse_positive(-1);

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().kind, ErrorKind::InvalidInput);
    EXPECT_EQ(result.error().message, "not positive");
}

TEST(ErrorTest, ResultHoldsTheValueOnSuccess) {
    const Result<int> result = parse_positive(5);

    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, 5);
}

TEST(ErrorTest, VoidResultCanReportSuccessAndFailure) {
    const Result<> ok{};
    const Result<> failed = fail(ErrorKind::Storage, "disk full");

    EXPECT_TRUE(ok.has_value());
    ASSERT_FALSE(failed.has_value());
    EXPECT_EQ(failed.error(), (Error{ErrorKind::Storage, "disk full"}));
}

TEST(ErrorTest, ToStringNamesEveryKind) {
    EXPECT_EQ(to_string(ErrorKind::Network), "network");
    EXPECT_EQ(to_string(ErrorKind::Auth), "auth");
    EXPECT_EQ(to_string(ErrorKind::Tls), "tls");
    EXPECT_EQ(to_string(ErrorKind::Storage), "storage");
    EXPECT_EQ(to_string(ErrorKind::Parse), "parse");
    EXPECT_EQ(to_string(ErrorKind::NotFound), "not found");
    EXPECT_EQ(to_string(ErrorKind::InvalidInput), "invalid input");
    EXPECT_EQ(to_string(ErrorKind::Cancelled), "cancelled");
}

}  // namespace
}  // namespace ec
