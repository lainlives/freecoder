#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <string_view>

#include "../agent/mock_transport.hpp"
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
  auto created = sdk::Client::create(sdk::ClientOptions{.load_plugins = false});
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
  auto created = sdk::Client::create(sdk::ClientOptions{.load_plugins = false});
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

TEST(TuiBackend, RejectsUnknownKeyAndBadValues) {
  auto created = sdk::Client::create(sdk::ClientOptions{.load_plugins = false});
  ASSERT_TRUE(created.has_value()) << created.error().message();
  auto client = std::move(*created);

  agent::test::MockHttpClient http;
  auto backend = make_local_backend(*client, &http, 0);

  EXPECT_FALSE(backend->set_setting("does.not.exist", "x").empty());
  EXPECT_FALSE(backend->set_setting("model.temperature", "hot").empty());
  EXPECT_FALSE(backend->set_setting("model.max_tokens", "many").empty());
}

}  // namespace
}  // namespace freecoder::tui
