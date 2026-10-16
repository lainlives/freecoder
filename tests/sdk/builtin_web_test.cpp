#include "freecoder/sdk/builtin_web.hpp"

#include <gtest/gtest.h>

#include <nlohmann/json.hpp>
#include <string>

#include "../agent/mock_transport.hpp"
#include "freecoder/plugin/registry.hpp"
#include "freecoder/plugin/tool.hpp"

namespace freecoder::sdk {
namespace {

using nlohmann::json;

TEST(BuiltinWeb, FetchStripsHtml) {
  agent::test::MockHttpClient http;
  http.response.status = 200;
  http.response.headers.push_back({"Content-Type", "text/html; charset=utf-8"});
  http.response.body =
      "<html><head><style>p{}</style></head><body>"
      "<h1>Hello</h1><p>A &amp; B</p><script>bad()</script></body></html>";

  plugin::ToolRegistry registry;
  ASSERT_TRUE(register_web_tools(registry, http).has_value());
  auto tool = registry.find("web.fetch");
  ASSERT_NE(tool, nullptr);

  plugin::ToolContext context;
  const json input = {{"url", "https://example.com"}};
  auto result = tool->invoke(input, context);
  ASSERT_TRUE(result.has_value()) << result.error().message();

  EXPECT_EQ(result->output.at("status"), 200);
  const std::string content = result->output.at("content").get<std::string>();
  EXPECT_EQ(content.find('<'), std::string::npos);  // tags stripped
  EXPECT_NE(content.find("Hello"), std::string::npos);
  EXPECT_NE(content.find("A & B"), std::string::npos);  // entity decoded
  EXPECT_EQ(content.find("bad()"), std::string::npos);  // script removed
}

TEST(BuiltinWeb, FetchReportsHttpError) {
  agent::test::MockHttpClient http;
  http.response.status = 404;
  http.response.body = "nope";

  plugin::ToolRegistry registry;
  ASSERT_TRUE(register_web_tools(registry, http).has_value());
  auto tool = registry.find("web.fetch");
  ASSERT_NE(tool, nullptr);

  plugin::ToolContext context;
  const json input = {{"url", "https://example.com/missing"}};
  auto result = tool->invoke(input, context);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().code(), core::ErrorCode::Unavailable);
}

}  // namespace
}  // namespace freecoder::sdk
