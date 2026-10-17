#include "freecoder/github/github.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <string>

#include "../agent/mock_transport.hpp"
#include "freecoder/core/config.hpp"
#include "freecoder/github/tools.hpp"
#include "freecoder/plugin/registry.hpp"
#include "freecoder/plugin/tool.hpp"

namespace freecoder::github {
namespace {

namespace fs = std::filesystem;
using nlohmann::json;

core::Config make_config(const json& document) {
  auto parsed = core::Config::parse(document.dump());
  EXPECT_TRUE(parsed.has_value()) << parsed.error().message();
  return std::move(*parsed);
}

TEST(GitHubConfig, AppliesDefaults) {
  auto config = make_config(json::object());
  const GitHubConfig github = GitHubConfig::from_config(config);

  EXPECT_FALSE(github.enabled);
  EXPECT_EQ(github.app_id, 5355785);
  EXPECT_EQ(github.api_url, "https://api.github.com");
  EXPECT_EQ(github.oauth_url, "https://github.com");
  EXPECT_TRUE(github.client_id.empty());
  EXPECT_TRUE(github.client_secret.empty());
}

TEST(GitHubConfig, ReadsValuesAndStripsTrailingSlash) {
  auto config = make_config({{"github",
                              {{"enabled", true},
                               {"app_id", 123456},
                               {"client_id", "Iv1.abc"},
                               {"client_secret", "shh"},
                               {"api_url", "https://ghe.example.com/api/v3/"},
                               {"oauth_url", "https://ghe.example.com/"}}}});
  const GitHubConfig github = GitHubConfig::from_config(config);

  EXPECT_TRUE(github.enabled);
  EXPECT_EQ(github.app_id, 123456);
  EXPECT_EQ(github.client_id, "Iv1.abc");
  EXPECT_EQ(github.client_secret, "shh");
  EXPECT_EQ(github.api_url, "https://ghe.example.com/api/v3");
  EXPECT_EQ(github.oauth_url, "https://ghe.example.com");
}

TEST(GitHubConfig, DefaultsToFreecoderAppId) {
  const GitHubConfig defaults;
  EXPECT_EQ(defaults.app_id, 5355785);
}

TEST(GitHubConfig, AcceptsTruthyEnabledForms) {
  EXPECT_TRUE(GitHubConfig::from_config(make_config({{"github", {{"enabled", 1}}}})).enabled);
  EXPECT_TRUE(GitHubConfig::from_config(make_config({{"github", {{"enabled", "yes"}}}})).enabled);
  EXPECT_TRUE(GitHubConfig::from_config(make_config({{"github", {{"enabled", "true"}}}})).enabled);
  EXPECT_FALSE(GitHubConfig::from_config(make_config({{"github", {{"enabled", 0}}}})).enabled);
  EXPECT_FALSE(GitHubConfig::from_config(make_config({{"github", {{"enabled", "off"}}}})).enabled);
}

TEST(GitHubUrlEncode, EscapesReservedCharacters) {
  EXPECT_EQ(url_encode("a b/c"), "a%20b%2Fc");
  EXPECT_EQ(url_encode("ok-._~"), "ok-._~");
  EXPECT_EQ(url_encode("100%"), "100%25");
}

TEST(GitHubTools, DisabledRegistersNothing) {
  auto config = make_config(json::object());  // github.enabled defaults false
  agent::test::MockHttpClient http;
  plugin::ToolRegistry registry;

  ASSERT_TRUE(register_github_tools(registry, config, http).has_value());
  EXPECT_FALSE(registry.contains("github.repo.get"));
  EXPECT_FALSE(registry.contains("github.auth.begin"));
  EXPECT_EQ(registry.size(), 0U);
}

TEST(GitHubTools, EnabledRegistersSuite) {
  auto config = make_config({{"github", {{"enabled", true}, {"client_id", "Iv1.abc"}}}});
  agent::test::MockHttpClient http;
  plugin::ToolRegistry registry;

  ASSERT_TRUE(register_github_tools(registry, config, http).has_value());
  for (const char* id :
       {"github.auth.begin", "github.auth.complete", "github.auth.status", "github.auth.logout",
        "github.request", "github.repo.get", "github.repo.commits", "github.issue.create",
        "github.pull.merge", "github.workflow.dispatch", "github.run.rerun",
        "github.release.create", "github.search.code", "github.docs.search"}) {
    EXPECT_TRUE(registry.contains(id)) << "missing tool: " << id;
  }
}

TEST(GitHubAuth, BeginRequiresClientId) {
  GitHubConfig config;  // no client_id
  agent::test::MockHttpClient http;
  GitHubAuth auth(config, http);

  auto result = auth.begin();
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().code(), core::ErrorCode::FailedPrecondition);
}

TEST(GitHubAuth, BeginParsesDeviceCode) {
  GitHubConfig config;
  config.client_id = "Iv1.abc";
  agent::test::MockHttpClient http;
  http.response.status = 200;
  http.response.body = json{{"device_code", "dev-123"},
                            {"user_code", "WXYZ-1234"},
                            {"verification_uri", "https://github.com/login/device"},
                            {"expires_in", 900},
                            {"interval", 5}}
                           .dump();

  GitHubAuth auth(config, http);
  auto code = auth.begin();
  ASSERT_TRUE(code.has_value()) << code.error().message();
  EXPECT_EQ(code->device_code, "dev-123");
  EXPECT_EQ(code->user_code, "WXYZ-1234");
  EXPECT_EQ(code->interval, 5);
  ASSERT_TRUE(auth.pending().has_value());
  EXPECT_EQ(auth.pending()->user_code, "WXYZ-1234");

  // The request should target the device-code endpoint with a form body.
  EXPECT_NE(http.last_request.url.find("/login/device/code"), std::string::npos);
  EXPECT_NE(http.last_request.body.find("client_id=Iv1.abc"), std::string::npos);
}

TEST(GitHubAuth, PollStoresTokenOnSuccess) {
  const fs::path token_path = fs::temp_directory_path() / "fc-github-test-token.json";
  fs::remove(token_path);

  GitHubConfig config;
  config.client_id = "Iv1.abc";
  config.token_path = token_path.string();

  agent::test::MockHttpClient http;
  http.response.status = 200;
  http.response.body =
      json{{"access_token", "ghu_secret"}, {"token_type", "bearer"}, {"scope", "repo"}}.dump();

  GitHubAuth auth(config, http);
  DeviceCode code;
  code.device_code = "dev-123";
  code.interval = 1;

  const PollResult result = auth.poll(code);
  EXPECT_EQ(result.state, PollState::Success);
  EXPECT_TRUE(auth.authenticated());
  EXPECT_EQ(auth.token().access_token, "ghu_secret");
  EXPECT_TRUE(fs::exists(token_path));

  // A fresh auth instance recovers the cached token.
  GitHubAuth reloaded(config, http);
  ASSERT_TRUE(reloaded.load_cached().has_value());
  EXPECT_EQ(reloaded.token().access_token, "ghu_secret");

  fs::remove(token_path);
}

TEST(GitHubAuth, PollReportsPending) {
  GitHubConfig config;
  config.client_id = "Iv1.abc";
  config.token_path = (fs::temp_directory_path() / "fc-github-pending.json").string();

  agent::test::MockHttpClient http;
  http.response.status = 200;
  http.response.body = json{{"error", "authorization_pending"}}.dump();

  GitHubAuth auth(config, http);
  DeviceCode code;
  code.device_code = "dev-123";
  const PollResult result = auth.poll(code);
  EXPECT_EQ(result.state, PollState::Pending);
  EXPECT_FALSE(auth.authenticated());
}

TEST(GitHubTools, RequestRequiresAuthentication) {
  auto config = make_config(
      {{"github",
        {{"enabled", true},
         {"client_id", "Iv1.abc"},
         {"token_path", (fs::temp_directory_path() / "fc-github-none.json").string()}}}});
  agent::test::MockHttpClient http;
  plugin::ToolRegistry registry;
  ASSERT_TRUE(register_github_tools(registry, config, http).has_value());

  auto tool = registry.find("github.request");
  ASSERT_NE(tool, nullptr);
  plugin::ToolContext context;
  auto result = tool->invoke({{"method", "GET"}, {"path", "/user"}}, context);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().code(), core::ErrorCode::Unauthenticated);
}

TEST(GitHubTools, SeededTokenEnablesRequest) {
  auto config = make_config({{"github",
                              {{"enabled", true},
                               {"client_id", "Iv1.abc"},
                               {"token", "ghu_seeded"},
                               {"api_url", "https://api.example.test"}}}});
  agent::test::MockHttpClient http;
  http.response.status = 200;
  http.response.body = json{{"login", "octocat"}}.dump();

  plugin::ToolRegistry registry;
  ASSERT_TRUE(register_github_tools(registry, config, http).has_value());

  auto tool = registry.find("github.repo.get");
  ASSERT_NE(tool, nullptr);
  plugin::ToolContext context;
  auto result = tool->invoke({{"owner", "octocat"}, {"repo", "hello-world"}}, context);
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_TRUE(result->output.at("ok").get<bool>());
  EXPECT_EQ(result->output.at("data").at("login"), "octocat");

  // Auth header and substituted path should be present.
  bool has_auth = false;
  for (const auto& header : http.last_request.headers) {
    if (header.name == "Authorization" && header.value == "Bearer ghu_seeded") {
      has_auth = true;
    }
  }
  EXPECT_TRUE(has_auth);
  EXPECT_EQ(http.last_request.url, "https://api.example.test/repos/octocat/hello-world");
}

TEST(GitHubTools, DocsSearchFindsMatches) {
  const fs::path dir = fs::temp_directory_path() / "fc-github-docs";
  fs::create_directories(dir);
  {
    std::ofstream(dir / "repos.md") << "The repositories API lets you create a repository.";
    std::ofstream(dir / "issues.md") << "Issues track bugs and feature requests.";
  }

  auto config = make_config(
      {{"github",
        {{"enabled", true},
         {"docs_dir", dir.string()},
         {"token_path", (fs::temp_directory_path() / "fc-github-docs-token.json").string()}}}});
  agent::test::MockHttpClient http;
  plugin::ToolRegistry registry;
  ASSERT_TRUE(register_github_tools(registry, config, http).has_value());

  auto tool = registry.find("github.docs.search");
  ASSERT_NE(tool, nullptr);
  plugin::ToolContext context;
  auto result = tool->invoke({{"query", "repository"}}, context);
  ASSERT_TRUE(result.has_value()) << result.error().message();
  const auto& results = result->output.at("results");
  ASSERT_EQ(results.size(), 1U);
  EXPECT_EQ(results.at(0).at("file"), "repos.md");

  fs::remove_all(dir);
}

}  // namespace
}  // namespace freecoder::github
