#include "freecoder/server/api.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "freecoder/agent/model.hpp"
#include "freecoder/agent/model_catalog.hpp"
#include "freecoder/core/cancellation.hpp"
#include "freecoder/core/event.hpp"
#include "freecoder/plugin/registry.hpp"
#include "freecoder/plugin/tool.hpp"
#include "freecoder/sdk/client.hpp"
#include "freecoder/server/client.hpp"
#include "freecoder/server/http.hpp"

#if defined(FREECODER_HAVE_CURL)
#include "../agent/mock_transport.hpp"
#include "freecoder/agent/transport.hpp"
#endif

namespace freecoder::server {
namespace {

using nlohmann::json;

#if defined(FREECODER_HAVE_CURL)

/// Spins up a real server (with the real API router and a mock provider) and a
/// client that talks to it over loopback TCP.
class ApiFixture {
 public:
  explicit ApiFixture(agent::ModelCatalogue* catalogue = nullptr) : provider_("mock") {
    auto created =
        sdk::Client::create(sdk::ClientOptions{.persist_sessions = false, .load_plugins = false});
    client_ = std::move(*created);
    (void)client_->start();
    register_echo(client_->tools());
    provider_.push_text("done");

    ApiContext context;
    context.client = client_.get();
    context.provider = &provider_;
    context.catalogue = catalogue;
    context.shutdown = shutdown_->token();

    ServerOptions server_options;
    server_options.port = 0;
    server_options.threads = 2;
    server_options.cancellation = shutdown_;
    server_ = std::make_unique<HttpServer>(server_options, make_router(context));
    (void)server_->start();

    http_ = std::make_unique<agent::CurlHttpClient>();
    api_ = std::make_unique<Client>(server_->url(), *http_);
  }

  ~ApiFixture() { server_->stop(); }

  [[nodiscard]] Client& api() { return *api_; }

  void publish(std::string topic) {
    client_->bus().publish(core::Event{std::move(topic), json::object()});
  }

 private:
  static void register_echo(plugin::ToolRegistry& registry) {
    plugin::ToolDescriptor echo;
    echo.id = "core.echo";
    echo.name = "Echo";
    echo.description = "Echo input";
    echo.input_schema = {{"type", "object"}};
    (void)registry.add(
        plugin::make_tool(std::move(echo), [](const json& input, plugin::ToolContext&) {
          return plugin::ToolResult{.output = input};
        }));
  }

  std::unique_ptr<sdk::Client> client_;
  agent::ScriptedModel provider_;
  std::shared_ptr<core::CancellationSource> shutdown_{std::make_shared<core::CancellationSource>()};
  std::unique_ptr<HttpServer> server_;
  std::unique_ptr<agent::CurlHttpClient> http_;
  std::unique_ptr<Client> api_;
};

TEST(ServerApi, HealthListsToolAndPluginCounts) {
  ApiFixture fixture;
  auto health = fixture.api().health();
  ASSERT_TRUE(health.has_value()) << health.error().message();
  EXPECT_EQ(health->at("status"), "ok");
  EXPECT_EQ(health->at("tools"), 1);
}

TEST(ServerApi, ListsToolsAndModels) {
  ApiFixture fixture;
  auto tools = fixture.api().list_tools();
  ASSERT_TRUE(tools.has_value());
  EXPECT_EQ(tools->at("tools")[0].at("id"), "core.echo");

  auto models = fixture.api().list_models();
  ASSERT_TRUE(models.has_value());
  EXPECT_GT(models->at("models").size(), 0U);
}

TEST(ServerApi, ModelsUsesLiveCatalogue) {
  agent::test::MockHttpClient http;
  http.response.status = 200;
  nlohmann::json body;
  body["data"] =
      nlohmann::json::array({{{"id", "acme/live-model"},
                              {"name", "Acme Live"},
                              {"context_length", 8192},
                              {"architecture", {{"output_modalities", {"text"}}}},
                              {"pricing", {{"prompt", "0.000001"}, {"completion", "0.000002"}}},
                              {"supported_parameters", {"tools"}}}});
  http.response.body = body.dump();

  agent::ModelCatalogue catalogue;
  catalogue.configure(&http);

  ApiFixture fixture(&catalogue);
  auto models = fixture.api().list_models();
  ASSERT_TRUE(models.has_value()) << models.error().message();
  ASSERT_EQ(models->at("models").size(), 1U);
  EXPECT_EQ(models->at("models")[0].at("id"), "acme/live-model");
}

TEST(ServerApi, InvokesTool) {
  ApiFixture fixture;
  auto result = fixture.api().invoke_tool("core.echo", {{"ping", 1}});
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result->at("output").at("ping"), 1);
}

TEST(ServerApi, UnknownToolReturns404) {
  ApiFixture fixture;
  auto result = fixture.api().invoke_tool("missing.tool", json::object());
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().code(), core::ErrorCode::NotFound);
}

TEST(ServerApi, RunsAgentAndPersistsSession) {
  ApiFixture fixture;
  auto run = fixture.api().run_agent({{"prompt", "hello"}});
  ASSERT_TRUE(run.has_value()) << run.error().message();
  EXPECT_EQ(run->at("state"), "done");
  const std::string session_id = run->at("session_id").get<std::string>();
  EXPECT_FALSE(session_id.empty());

  auto messages = fixture.api().session_messages(session_id);
  ASSERT_TRUE(messages.has_value());
  EXPECT_GE(messages->at("messages").size(), 2U);
}

TEST(ServerApi, CreatesSession) {
  ApiFixture fixture;
  auto created = fixture.api().create_session({{"title", "t"}});
  ASSERT_TRUE(created.has_value()) << created.error().message();
  const std::string id = created->at("id").get<std::string>();

  auto messages = fixture.api().session_messages(id);
  ASSERT_TRUE(messages.has_value());
  EXPECT_TRUE(messages->at("messages").empty());
}

TEST(ServerApi, ListsSessions) {
  ApiFixture fixture;
  auto first = fixture.api().create_session({{"title", "one"}});
  ASSERT_TRUE(first.has_value()) << first.error().message();
  const std::string id = first->at("id").get<std::string>();

  auto sessions = fixture.api().list_sessions();
  ASSERT_TRUE(sessions.has_value()) << sessions.error().message();
  const auto& list = sessions->at("sessions");
  ASSERT_FALSE(list.empty());

  bool found = false;
  for (const auto& session : list) {
    if (session.at("id") == id) {
      found = true;
      EXPECT_EQ(session.at("metadata").at("title"), "one");
      EXPECT_TRUE(session.contains("message_count"));
    }
  }
  EXPECT_TRUE(found);
}

TEST(ServerApi, EventsStreamDeliversPublishedEvents) {
  ApiFixture fixture;
  std::vector<std::string> topics;
  core::CancellationSource stop;

  std::thread publisher([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    fixture.publish("agent.step");
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    stop.cancel();
  });

  auto status = fixture.api().subscribe_events(
      [&](const json& event) {
        topics.push_back(event.at("topic").get<std::string>());
        return true;
      },
      "*", stop.token());
  publisher.join();

  ASSERT_TRUE(status.has_value()) << status.error().message();
  ASSERT_FALSE(topics.empty());
  EXPECT_EQ(topics.front(), "agent.step");
}

#endif  // FREECODER_HAVE_CURL

}  // namespace
}  // namespace freecoder::server