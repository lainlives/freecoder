#include "freecoder/core/config.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace freecoder::core {
namespace {

TEST(Config, ParsesObject) {
  auto config = Config::parse(R"({"server": {"port": 8080, "host": "0.0.0.0"}})");
  ASSERT_TRUE(config.has_value());

  auto port = config->get<int>("server.port");
  ASSERT_TRUE(port.has_value());
  EXPECT_EQ(*port, 8080);

  auto host = config->get<std::string>("server.host");
  ASSERT_TRUE(host.has_value());
  EXPECT_EQ(*host, "0.0.0.0");
}

TEST(Config, MissingKeyIsNotFound) {
  auto config = Config::parse("{}");
  ASSERT_TRUE(config.has_value());
  auto missing = config->get<int>("nope");
  ASSERT_FALSE(missing.has_value());
  EXPECT_EQ(missing.error().code(), ErrorCode::NotFound);
}

TEST(Config, WrongTypeIsInvalidArgument) {
  auto config = Config::parse(R"({"port": "not-a-number"})");
  ASSERT_TRUE(config.has_value());
  auto port = config->get<int>("port");
  ASSERT_FALSE(port.has_value());
  EXPECT_EQ(port.error().code(), ErrorCode::InvalidArgument);
}

TEST(Config, RejectsNonObjectRoot) {
  auto config = Config::parse("[1, 2, 3]");
  ASSERT_FALSE(config.has_value());
  EXPECT_EQ(config.error().code(), ErrorCode::InvalidArgument);
}

TEST(Config, MergeDeepMergesObjects) {
  auto config = Config::parse(R"({"a": {"x": 1, "y": 2}})");
  ASSERT_TRUE(config.has_value());
  config->merge(nlohmann::json::parse(R"({"a": {"y": 3, "z": 4}})"));
  EXPECT_EQ(config->get<int>("a.x").value(), 1);
  EXPECT_EQ(config->get<int>("a.y").value(), 3);
  EXPECT_EQ(config->get<int>("a.z").value(), 4);
}

TEST(Config, EnvironmentOverlayParsesTypesAndNesting) {
  const std::vector<std::string> env{
      "FREECODER__SERVER__PORT=9090",
      "FREECODER__SERVER__HOST=localhost",
      "FREECODER__DEBUG__ENABLED=true",
      "UNRELATED=ignored",
  };
  const auto overlay = config_from_environment(env);

  auto config = Config::parse("{}");
  ASSERT_TRUE(config.has_value());
  config->merge(overlay);

  EXPECT_EQ(config->get<int>("server.port").value(), 9090);
  EXPECT_EQ(config->get<std::string>("server.host").value(), "localhost");
  EXPECT_EQ(config->get<bool>("debug.enabled").value(), true);
  EXPECT_FALSE(config->contains("unrelated"));
}

TEST(Config, ArrayIndexResolution) {
  auto config = Config::parse(R"({"items": [{"id": "a"}, {"id": "b"}]})");
  ASSERT_TRUE(config.has_value());
  EXPECT_EQ(config->get<std::string>("items.1.id").value(), "b");
}

}  // namespace
}  // namespace freecoder::core
