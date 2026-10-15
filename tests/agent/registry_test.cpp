#include "freecoder/agent/registry.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace freecoder::agent {
namespace {

TEST(ModelRegistry, DefaultsArePopulated) {
  const ModelRegistry registry = ModelRegistry::with_defaults();
  EXPECT_GT(registry.size(), 0U);
  EXPECT_TRUE(registry.contains("openai/gpt-4o-mini"));
}

TEST(ModelRegistry, FindsByAlias) {
  const ModelRegistry registry = ModelRegistry::with_defaults();
  auto mini = registry.find("gpt-4o-mini");
  ASSERT_TRUE(mini.has_value());
  EXPECT_EQ(mini->id, "openai/gpt-4o-mini");
  EXPECT_EQ(mini->provider, "openrouter");
  EXPECT_TRUE(mini->supports_tools);
}

TEST(ModelRegistry, UnknownModelIsAbsent) {
  const ModelRegistry registry = ModelRegistry::with_defaults();
  EXPECT_FALSE(registry.find("does-not-exist").has_value());
  EXPECT_FALSE(registry.contains("does-not-exist"));
}

TEST(ModelRegistry, ListIsSortedById) {
  const ModelRegistry registry = ModelRegistry::with_defaults();
  const auto list = registry.list();
  for (std::size_t i = 1; i < list.size(); ++i) {
    EXPECT_LT(list[i - 1].id, list[i].id);
  }
}

TEST(ModelRegistry, FallbackChainPrefersSameProvider) {
  const ModelRegistry registry = ModelRegistry::with_defaults();
  const auto chain = registry.fallback_chain("openai/gpt-4o-mini", 3);
  ASSERT_FALSE(chain.empty());
  EXPECT_EQ(chain.front().id, "openai/gpt-4o-mini");
  // Remaining candidates should be openrouter models (same provider).
  for (std::size_t i = 1; i < chain.size(); ++i) {
    EXPECT_EQ(chain[i].provider, "openrouter");
  }
}

TEST(ModelRegistry, FallbackChainRespectsLimit) {
  const ModelRegistry registry = ModelRegistry::with_defaults();
  const auto chain = registry.fallback_chain("openai/gpt-4o-mini", 2);
  EXPECT_LE(chain.size(), 2U);
}

TEST(ModelRegistry, FallbackChainUnknownIsEmpty) {
  const ModelRegistry registry = ModelRegistry::with_defaults();
  EXPECT_TRUE(registry.fallback_chain("nope", 3).empty());
}

TEST(ModelRegistry, AddRegistersAliases) {
  ModelRegistry registry;
  registry.add(ModelInfo{.id = "x/y", .provider = "openai", .aliases = {"x"}});
  EXPECT_TRUE(registry.contains("x/y"));
  EXPECT_TRUE(registry.contains("x"));
  EXPECT_EQ(registry.find("x")->id, "x/y");
}

}  // namespace
}  // namespace freecoder::agent