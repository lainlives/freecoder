#include "freecoder/agent/model_catalog.hpp"

#include <gtest/gtest.h>

#include <cstdlib>
#include <nlohmann/json.hpp>
#include <string>

#include "freecoder/agent/transport.hpp"
#include "mock_transport.hpp"

namespace freecoder::agent {
namespace {

nlohmann::json sample_catalogue() {
  nlohmann::json body;
  body["data"] = nlohmann::json::array(
      {{{"id", "openai/gpt-4o-mini"},
        {"name", "OpenAI: GPT-4o-mini"},
        {"context_length", 128000},
        {"architecture",
         {{"input_modalities", {"text", "image"}}, {"output_modalities", {"text"}}}},
        {"pricing", {{"prompt", "0.00000015"}, {"completion", "0.0000006"}}},
        {"top_provider", {{"max_completion_tokens", 16384}}},
        {"supported_parameters", {"tools", "temperature"}}},
       {{"id", "acme/image-model"},
        {"name", "Acme Image"},
        {"context_length", 4096},
        {"architecture", {{"output_modalities", {"image"}}}},
        {"supported_parameters", nlohmann::json::array()}}});
  body["total_count"] = 2;
  return body;
}

TEST(ModelCatalog, ParsesFieldsAndPrices) {
  auto models = parse_openrouter_models(sample_catalogue().dump());
  ASSERT_TRUE(models.has_value()) << models.error().message();
  // The image-only model is filtered out.
  ASSERT_EQ(models->size(), 1U);

  const ModelInfo& model = models->front();
  EXPECT_EQ(model.id, "openai/gpt-4o-mini");
  EXPECT_EQ(model.provider, "openrouter");
  EXPECT_EQ(model.display_name, "OpenAI: GPT-4o-mini");
  EXPECT_EQ(model.context_window, 128000);
  EXPECT_EQ(model.max_output_tokens, 16384);
  EXPECT_TRUE(model.supports_tools);
  EXPECT_TRUE(model.supports_vision);
  EXPECT_NEAR(model.prompt_price, 0.15, 1e-9);
  EXPECT_NEAR(model.completion_price, 0.60, 1e-9);
}

TEST(ModelCatalog, RejectsInvalidJson) {
  auto models = parse_openrouter_models("{ not json");
  ASSERT_FALSE(models.has_value());
  EXPECT_EQ(models.error().code(), core::ErrorCode::InvalidArgument);
}

TEST(ModelCatalog, RejectsMissingDataArray) {
  auto models = parse_openrouter_models(R"({"total_count": 0})");
  ASSERT_FALSE(models.has_value());
  EXPECT_EQ(models.error().code(), core::ErrorCode::InvalidArgument);
}

TEST(ModelCatalog, FetchSendsBearerToken) {
  test::MockHttpClient http;
  http.response.status = 200;
  http.response.body = sample_catalogue().dump();

  auto models = fetch_openrouter_models(http, "test-key");
  ASSERT_TRUE(models.has_value()) << models.error().message();
  EXPECT_EQ(models->size(), 1U);
  EXPECT_EQ(http.last_request.method, "GET");
  EXPECT_EQ(http.last_request.url, std::string(kOpenRouterModelsUrl));

  bool has_auth = false;
  for (const auto& header : http.last_request.headers) {
    if (header.name == "Authorization" && header.value == "Bearer test-key") {
      has_auth = true;
    }
  }
  EXPECT_TRUE(has_auth);
}

TEST(ModelCatalog, FetchOmitsAuthorizationWithoutKey) {
  test::MockHttpClient http;
  http.response.status = 200;
  http.response.body = sample_catalogue().dump();

  auto models = fetch_openrouter_models(http, "");
  ASSERT_TRUE(models.has_value());
  for (const auto& header : http.last_request.headers) {
    EXPECT_NE(header.name, "Authorization");
  }
}

TEST(ModelCatalog, FetchReportsHttpError) {
  test::MockHttpClient http;
  http.response.status = 503;
  http.response.body = "unavailable";

  auto models = fetch_openrouter_models(http);
  ASSERT_FALSE(models.has_value());
  EXPECT_EQ(models.error().code(), core::ErrorCode::Unavailable);
}

TEST(ModelCatalog, ReadsKeyFromEnvironment) {
  ::setenv("OPENROUTER_API_KEY", "env-key", 1);
  EXPECT_EQ(openrouter_api_key_from_env(), "env-key");
  ::unsetenv("OPENROUTER_API_KEY");
  EXPECT_TRUE(openrouter_api_key_from_env().empty());
}

TEST(ModelCatalog, OfflineCatalogueFallsBackToDefaults) {
  ModelCatalogue catalogue;  // No transport configured.
  const auto models = catalogue.list();
  EXPECT_EQ(models.size(), ModelRegistry::with_defaults().size());
}

TEST(ModelCatalog, CatalogueCachesLiveList) {
  test::MockHttpClient http;
  http.response.status = 200;
  http.response.body = sample_catalogue().dump();

  ModelCatalogue catalogue;
  catalogue.configure(&http);

  const auto first = catalogue.list();
  ASSERT_EQ(first.size(), 1U);
  EXPECT_EQ(first.front().id, "openai/gpt-4o-mini");
  EXPECT_EQ(http.calls, 1);

  // A second call within the TTL is served from cache (no extra request).
  const auto second = catalogue.list();
  EXPECT_EQ(second.size(), 1U);
  EXPECT_EQ(http.calls, 1);
}

TEST(ModelCatalog, CatalogueInvalidateForcesRefresh) {
  test::MockHttpClient http;
  http.response.status = 200;
  http.response.body = sample_catalogue().dump();

  ModelCatalogue catalogue;
  catalogue.configure(&http);
  (void)catalogue.list();
  catalogue.invalidate();
  (void)catalogue.list();
  EXPECT_EQ(http.calls, 2);
}

}  // namespace
}  // namespace freecoder::agent
