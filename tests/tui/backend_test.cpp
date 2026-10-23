#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>
#include <string_view>

#if !defined(_WIN32)
#include <unistd.h>
#endif

#include "../agent/mock_transport.hpp"
#include "freecoder/plugin/builtin_tools.hpp"
#include "freecoder/plugin/registry.hpp"
#include "freecoder/sdk/client.hpp"
#include "freecoder/tui/backends.hpp"

namespace freecoder::tui {
namespace {

[[nodiscard]] const Setting* find_setting(const std::vector<Setting>& settings,
                                          std::string_view key) {
  for (const auto& setting : settings) {
    if (setting.key == key) {
      return &setting;
    }
  }
  return nullptr;
}

TEST(TuiBackend, LocalSettingsExposeProviderAndSampling) {
  auto created =
      sdk::Client::create(sdk::ClientOptions{.persist_sessions = false, .load_plugins = false});
  ASSERT_TRUE(created.has_value()) << created.error().message();
  auto client = std::move(*created);

  agent::test::MockHttpClient http;
  auto backend = make_local_backend(*client, &http, 0);

  const auto settings = backend->settings();
  const Setting* provider = find_setting(settings, "model.provider");
  const Setting* temperature = find_setting(settings, "model.temperature");
  const Setting* api_key = find_setting(settings, "model.api_key");
  ASSERT_NE(provider, nullptr);
  ASSERT_NE(temperature, nullptr);
  ASSERT_NE(api_key, nullptr);
  EXPECT_EQ(provider->kind, SettingKind::Enum);
  EXPECT_EQ(temperature->kind, SettingKind::Decimal);
  EXPECT_TRUE(api_key->masked);
}

TEST(TuiBackend, SetSettingMergesConfigAndRebuildsProvider) {
  auto created =
      sdk::Client::create(sdk::ClientOptions{.persist_sessions = false, .load_plugins = false});
  ASSERT_TRUE(created.has_value()) << created.error().message();
  auto client = std::move(*created);

  agent::test::MockHttpClient http;
  auto backend = make_local_backend(*client, &http, 0);

  EXPECT_TRUE(backend->set_setting("model.provider", "openrouter").empty());
  EXPECT_TRUE(backend->set_setting("model.name", "openai/gpt-4o-mini").empty());
  EXPECT_TRUE(backend->set_setting("model.temperature", "0.5").empty());
  EXPECT_TRUE(backend->set_setting("model.stream", "true").empty());

  const auto& config = client->config();
  ASSERT_TRUE(config.find("model.provider").has_value());
  EXPECT_EQ(config.find("model.provider")->get<std::string>(), "openrouter");
  EXPECT_DOUBLE_EQ(config.find("model.temperature")->get<double>(), 0.5);
  EXPECT_TRUE(config.find("model.stream")->get<bool>());

  // A configured model rebuilds the provider; describe reflects it.
  EXPECT_NE(backend->describe().find("gpt-4o-mini"), std::string::npos);

  // The menu now reports the applied values.
  const auto settings = backend->settings();
  EXPECT_EQ(find_setting(settings, "model.provider")->value, "openrouter");
  EXPECT_EQ(find_setting(settings, "model.temperature")->value, "0.5");
  EXPECT_EQ(find_setting(settings, "model.stream")->value, "true");
}

TEST(TuiBackend, SelectingOpenRouterSetsEndpoint) {
  auto created =
      sdk::Client::create(sdk::ClientOptions{.persist_sessions = false, .load_plugins = false});
  ASSERT_TRUE(created.has_value()) << created.error().message();
  auto client = std::move(*created);

  agent::test::MockHttpClient http;
  auto backend = make_local_backend(*client, &http, 0);

  ASSERT_TRUE(backend->set_setting("model.provider", "openrouter").empty());
  auto base = client->config().find("model.base_url");
  ASSERT_TRUE(base.has_value());
  EXPECT_EQ(base->get<std::string>(), "https://openrouter.ai/api/v1");
}

TEST(TuiBackend, ListProviderModelsUsesSource) {
  auto created =
      sdk::Client::create(sdk::ClientOptions{.persist_sessions = false, .load_plugins = false});
  ASSERT_TRUE(created.has_value()) << created.error().message();
  auto client = std::move(*created);
  client->merge_config(
      {{"model", {{"provider", "openai"}, {"base_url", "https://api.openai.com/v1"}}}});

  agent::test::MockHttpClient http;
  http.response.status = 200;
  http.response.body = R"({"data":[{"id":"gpt-4o-mini"}]})";

  auto backend = make_local_backend(*client, &http, 0);
  const auto models = backend->list_provider_models();
  ASSERT_EQ(models.size(), 1U);
  EXPECT_EQ(models.front(), "gpt-4o-mini");
  EXPECT_EQ(http.last_request.url, "https://api.openai.com/v1/models");
}

TEST(TuiBackend, SaveSettingsPersistsChangedKeysWithoutSecrets) {
  const auto dir = std::filesystem::temp_directory_path() /
                   ("freecoder-tui-persist-" + std::to_string(::getpid()));
  std::filesystem::create_directories(dir);
  {
    auto created = sdk::Client::create(
        sdk::ClientOptions{.project_root = dir, .persist_sessions = false, .load_plugins = false});
    ASSERT_TRUE(created.has_value()) << created.error().message();
    auto client = std::move(*created);

    agent::test::MockHttpClient http;
    auto backend = make_local_backend(*client, &http, 0);
    ASSERT_TRUE(backend->set_setting("model.provider", "openrouter").empty());
    ASSERT_TRUE(backend->set_setting("model.name", "openai/gpt-4o-mini").empty());
    ASSERT_TRUE(backend->set_setting("model.api_key", "sk-secret").empty());
    EXPECT_TRUE(backend->save_settings().empty());
  }

  std::ifstream input(dir / "freecoder.jsonc");
  ASSERT_TRUE(input.good());
  std::ostringstream buffer;
  buffer << input.rdbuf();
  const auto document = nlohmann::json::parse(buffer.str());
  EXPECT_EQ(document["model"]["provider"], "openrouter");
  EXPECT_EQ(document["model"]["name"], "openai/gpt-4o-mini");
  EXPECT_FALSE(document["model"].contains("api_key"));  // Secrets are never written.

  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
}

TEST(TuiBackend, DescribeReflectsConfiguredProvider) {
  auto created =
      sdk::Client::create(sdk::ClientOptions{.persist_sessions = false, .load_plugins = false});
  ASSERT_TRUE(created.has_value()) << created.error().message();
  auto client = std::move(*created);

  agent::test::MockHttpClient http;
  auto backend = make_local_backend(*client, &http, 0);

  EXPECT_NE(backend->describe().find("no provider"), std::string::npos);

  ASSERT_TRUE(backend->set_setting("model.provider", "openrouter").empty());
  ASSERT_TRUE(backend->set_setting("model.name", "openai/gpt-4o-mini").empty());

  const std::string summary = backend->describe();
  EXPECT_NE(summary.find("openrouter"), std::string::npos);
  EXPECT_NE(summary.find("gpt-4o-mini"), std::string::npos);
}

TEST(TuiBackend, RejectsUnknownKeyAndBadValues) {
  auto created =
      sdk::Client::create(sdk::ClientOptions{.persist_sessions = false, .load_plugins = false});
  ASSERT_TRUE(created.has_value()) << created.error().message();
  auto client = std::move(*created);

  agent::test::MockHttpClient http;
  auto backend = make_local_backend(*client, &http, 0);

  EXPECT_FALSE(backend->set_setting("does.not.exist", "x").empty());
  EXPECT_FALSE(backend->set_setting("model.temperature", "hot").empty());
  EXPECT_FALSE(backend->set_setting("model.max_tokens", "many").empty());
}

TEST(TuiBackend, ListsTodosFromTodoStore) {
  auto created =
      sdk::Client::create(sdk::ClientOptions{.persist_sessions = false, .load_plugins = false});
  ASSERT_TRUE(created.has_value()) << created.error().message();
  auto client = std::move(*created);
  ASSERT_TRUE(plugin::register_todo_tools(client->tools()).has_value());

  agent::test::MockHttpClient http;
  auto backend = make_local_backend(*client, &http, 0);

  // Empty to start.
  const auto empty = backend->list_todos();
  ASSERT_EQ(empty.size(), 1U);
  EXPECT_NE(empty.front().find("no todos"), std::string::npos);

  const nlohmann::json written = {
      {"todos", {{{"content", "ship todos"}, {"status", "in_progress"}, {"priority", "high"}}}}};
  ASSERT_TRUE(client->call_tool("todo.write", written).has_value());

  const auto lines = backend->list_todos();
  ASSERT_EQ(lines.size(), 1U);
  EXPECT_NE(lines.front().find("[~]"), std::string::npos);
  EXPECT_NE(lines.front().find("ship todos"), std::string::npos);
  EXPECT_NE(lines.front().find("high"), std::string::npos);
}

TEST(TuiBackend, ListsPinnedMessagesFromActiveSession) {
  auto created =
      sdk::Client::create(sdk::ClientOptions{.persist_sessions = false, .load_plugins = false});
  ASSERT_TRUE(created.has_value()) << created.error().message();
  auto client = std::move(*created);

  agent::test::MockHttpClient http;
  auto backend = make_local_backend(*client, &http, 0);

  // No active session yet.
  const auto idle = backend->list_pinned();
  ASSERT_EQ(idle.size(), 1U);
  EXPECT_NE(idle.front().find("no active session"), std::string::npos);

  auto session = client->session_store()->create_session();
  ASSERT_TRUE(session.has_value());
  EXPECT_TRUE(backend->select_session(*session).empty());

  // A fresh session has nothing pinned.
  const auto empty = backend->list_pinned();
  ASSERT_EQ(empty.size(), 1U);
  EXPECT_NE(empty.front().find("no pinned messages"), std::string::npos);

  // A pinned message round-trips through the stored JSON schema.
  auto note = agent::Message::text_message(agent::Role::User, "remember the milk");
  note.id = "m_pin";
  nlohmann::json metadata = {{"pinned_messages", nlohmann::json::array({note})}};
  ASSERT_TRUE(client->session_store()->update_metadata(*session, std::move(metadata)));

  const auto lines = backend->list_pinned();
  ASSERT_EQ(lines.size(), 2U);
  EXPECT_NE(lines.front().find("pinned messages"), std::string::npos);
  EXPECT_NE(lines[1].find("[0] user: remember the milk"), std::string::npos);
}

}  // namespace
}  // namespace freecoder::tui
