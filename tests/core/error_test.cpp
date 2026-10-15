#include "freecoder/core/error.hpp"

#include <gtest/gtest.h>

#include <string>

namespace freecoder::core {
namespace {

TEST(Error, DefaultIsOk) {
  const Error error;
  EXPECT_EQ(error.code(), ErrorCode::Ok);
  EXPECT_FALSE(static_cast<bool>(error));
}

TEST(Error, CarriesCodeAndMessage) {
  const Error error{ErrorCode::NotFound, "missing"};
  EXPECT_EQ(error.code(), ErrorCode::NotFound);
  EXPECT_EQ(error.message(), "missing");
  EXPECT_TRUE(static_cast<bool>(error));
}

TEST(Error, CodesHaveStableNames) {
  EXPECT_EQ(to_string(ErrorCode::Ok), "ok");
  EXPECT_EQ(to_string(ErrorCode::InvalidArgument), "invalid_argument");
  EXPECT_EQ(to_string(ErrorCode::AlreadyExists), "already_exists");
  EXPECT_EQ(to_string(ErrorCode::Internal), "internal");
}

}  // namespace
}  // namespace freecoder::core
