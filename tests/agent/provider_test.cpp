#include "freecoder/agent/provider.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "freecoder/agent/model.hpp"
#include "freecoder/agent/registry.hpp"
#include "freecoder/core/config.hpp"
#include "freecoder/core/event_bus.hpp"
#include "mock_transport.hpp"

namespace freecoder::agent {
namespace {

TEST(FallbackProvider, RetryableCodes) {
  EXPECT_TRUE(FallbackProvider::retryable(core::ErrorCode::Unavailable));
  EXPECT_TRUE(FallbackProvider::retryable(core::ErrorCode::Timeout));
  EXPECT_TRUE(FallbackProvider::retryable(core::ErrorCode::ResourceExhausted));
  EXPECT_FALSE(FallbackProvider::retryable(core::ErrorCode::InvalidArgument));
  EXPECT_FALSE(FallbackProvider::retryable(core::ErrorCode::Unauthenticated));
}

TEST(FallbackProvider, FallsThroughOnRetryableError) {
  auto primary = std::make_shared<ScriptedModel>("primary");
  primary->push_error(core::Error{core::ErrorCode::Unavailable, "primary down"});
  auto secondary = std::make_shared<ScriptedModel>("secondary");
  secondary->push_text("recovered");

  auto bus = core::EventBus::create();
  int fallbacks = 0;
  auto sub = bus->subscribe("provider.fallback", [&](const core::Event&) { ++fallbacks; });

  FallbackProvider provider({FallbackEntry{primary, "m1"}, FallbackEntry{secondary, "m2"}}, bus);

  GenerateRequest request;
  request.messages = {Message::text_message(Role::User, "hi")};

  auto response = provider.generate(request, {});
  ASSERT_TRUE(response.has_value()) << response.error().message();
  EXPECT_EQ(response->message.text(), "recovered");
  EXPECT_EQ(primary->calls(), 1U);
  EXPECT_EQ(secondary->calls(), 1U);
  EXPECT_EQ(fallbacks, 1);
  EXPECT_EQ(response->message.model, "secondary");
}

TEST(FallbackProvider, DoesNotFallThroughOnNonRetryableError) {
  auto primary = std::make_shared<ScriptedModel>("primary");
  primary->push_error(core::Error{core::ErrorCode::InvalidArgument, "bad request"});
  auto secondary = std::make_shared<ScriptedModel>("secondary");
  secondary->push_text("should not run");

  FallbackProvider provider({FallbackEntry{primary, ""}, FallbackEntry{secondary, ""}});

  GenerateRequest request;
  request.messages = {Message::text_message(Role::User, "hi")};

  auto response = provider.generate(request, {});
  ASSERT_FALSE(response.has_value());
  EXPECT_EQ(response.error().code(), core::ErrorCode::InvalidArgument);
  EXPECT_EQ(secondary->calls(), 0U);
}

TEST(ProviderFactory, BuildsByKind) {
  test::MockHttpClient http;

  auto openrouter = make_provider(
      ProviderSpec{.provider = "openrouter", .model = "openai/gpt-4o-mini"}, http, nullptr);
  ASSERT_TRUE(openrouter.has_value());
  EXPECT_EQ((*openrouter)->id(), "openrouter");

  auto llama = make_provider(ProviderSpec{.provider = "llama", .model = "local"}, http, nullptr);
  ASSERT_TRUE(llama.has_value());
  EXPECT_EQ((*llama)->id(), "llama-server");

  auto anthropic = make_provider(
      ProviderSpec{.provider = "anthropic", .model = "claude-3-5-haiku-latest"}, http, nullptr);
  ASSERT_TRUE(anthropic.has_value());
  EXPECT_EQ((*anthropic)->id(), "anthropic");
}

TEST(ProviderFactory, RequiresModelName) {
  test::MockHttpClient http;
  auto provider = make_provider(ProviderSpec{.provider = "llama"}, http, nullptr);
  ASSERT_FALSE(provider.has_value());
  EXPECT_EQ(provider.error().code(), core::ErrorCode::FailedPrecondition);
}

TEST(ProviderFactory, WithFallbacksBuildsChain) {
  test::MockHttpClient http;
  const ModelRegistry registry = ModelRegistry::with_defaults();

  auto provider = make_provider_with_fallbacks(
      ProviderSpec{.provider = "openrouter", .model = "openai/gpt-4o-mini"}, registry, http,
      nullptr, 2);
  ASSERT_TRUE(provider.has_value()) << provider.error().message();
  EXPECT_NE((*provider)->id().find("fallback"), std::string_view::npos);
}

TEST(ProviderFactory, UnknownModelHasNoFallbacks) {
  test::MockHttpClient http;
  const ModelRegistry registry = ModelRegistry::with_defaults();

  auto provider = make_provider_with_fallbacks(
      ProviderSpec{.provider = "openai", .model = "custom-model"}, registry, http, nullptr, 2);
  ASSERT_TRUE(provider.has_value());
  EXPECT_EQ((*provider)->id(), "openai");  // single provider, no fallback wrapper
}

TEST(ProviderFactory, SpecFromConfig) {
  auto config = core::Config::parse(R"({
    "model": {"provider": "anthropic", "name": "claude-3-5-sonnet-latest",
              "api_key": "ak", "base_url": "https://example.test/v1"}
  })");
  ASSERT_TRUE(config.has_value());
  auto spec = provider_spec_from(*config);
  ASSERT_TRUE(spec.has_value()) << spec.error().message();
  EXPECT_EQ(spec->provider, "anthropic");
  EXPECT_EQ(spec->model, "claude-3-5-sonnet-latest");
  EXPECT_EQ(spec->api_key, "ak");
  EXPECT_EQ(spec->base_url, "https://example.test/v1");

  // Override wins.
  auto overridden = provider_spec_from(*config, "llama");
  ASSERT_TRUE(overridden.has_value());
  EXPECT_EQ(overridden->provider, "llama");
}

}  // namespace
}  // namespace freecoder::agent