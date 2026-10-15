#include "freecoder/agent/llama_cpp.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <string>

#include "freecoder/agent/message.hpp"
#include "freecoder/core/event_bus.hpp"

namespace freecoder::agent {
namespace {

TEST(LlamaCppProvider, ReportsNotReadyWithoutModelPath) {
  LlamaCppProvider provider(LlamaCppConfig{}, nullptr);
  EXPECT_FALSE(provider.ready());
  EXPECT_FALSE(provider.load_error().empty());
  EXPECT_EQ(provider.id(), "llama.cpp");
}

TEST(LlamaCppProvider, ReportsNotReadyWhenModelFileMissing) {
  LlamaCppConfig config;
  config.model_path = "/nonexistent/model.gguf";
  config.model_alias = "local-model";
  LlamaCppProvider provider(config, nullptr);
  EXPECT_FALSE(provider.ready());
  EXPECT_NE(provider.load_error().find("model.gguf"), std::string::npos);
  EXPECT_EQ(provider.id(), "local-model");
}

TEST(LlamaCppProvider, GenerateFailsWhenModelNotLoaded) {
  LlamaCppConfig config;
  config.model_path = "/nonexistent/model.gguf";
  LlamaCppProvider provider(config, nullptr);

  GenerateRequest request;
  request.messages = {Message::text_message(Role::User, "hi")};
  auto response = provider.generate(request, {});
  ASSERT_FALSE(response.has_value());
  EXPECT_EQ(response.error().code(), core::ErrorCode::FailedPrecondition);
}

TEST(LlamaCppProvider, IdDefaultsToLlamaCpp) {
  LlamaCppProvider provider(LlamaCppConfig{}, nullptr);
  EXPECT_EQ(provider.id(), "llama.cpp");
}

}  // namespace
}  // namespace freecoder::agent
