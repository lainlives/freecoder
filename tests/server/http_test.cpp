#include "freecoder/server/http.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <string>
#include <thread>
#include <vector>

#include "freecoder/server/client.hpp"

#if defined(FREECODER_HAVE_CURL)
#include "freecoder/agent/transport.hpp"
#endif

namespace freecoder::server {
namespace {

using nlohmann::json;

TEST(ServerRouter, MatchesExactAndParams) {
  Router router;
  router.get("/health", [](const Request&) { return Response::json(200, {{"ok", true}}); });
  router.post("/v1/tools/:id/invoke", [](const Request& request) {
    return Response::json(200, {{"id", request.params.at("id")}});
  });

  Request get_request;
  get_request.method = "GET";
  get_request.path = "/health";
  auto response = router.dispatch(get_request);
  EXPECT_EQ(response.status, 200);

  Request invoke;
  invoke.method = "POST";
  invoke.path = "/v1/tools/core.echo/invoke";
  auto invoke_response = router.dispatch(invoke);
  EXPECT_EQ(invoke_response.status, 200);
  EXPECT_EQ(json::parse(invoke_response.body).at("id"), "core.echo");
}

TEST(ServerRouter, ReportsNotFoundAndMethodNotAllowed) {
  Router router;
  router.get("/health", [](const Request&) { return Response::text(200, "ok"); });

  Request missing;
  missing.method = "GET";
  missing.path = "/nope";
  EXPECT_EQ(router.dispatch(missing).status, 404);

  Request wrong_method;
  wrong_method.method = "POST";
  wrong_method.path = "/health";
  EXPECT_EQ(router.dispatch(wrong_method).status, 405);
}

TEST(ServerRequest, ParsesQueryAndJson) {
  Request request;
  request.query = "topic=session.*&limit=10";
  const auto params = request.query_params();
  EXPECT_EQ(params.at("topic"), "session.*");
  EXPECT_EQ(params.at("limit"), "10");

  request.body = R"({"a": 1})";
  auto parsed = request.json();
  ASSERT_TRUE(parsed.has_value());
  EXPECT_EQ(parsed->at("a"), 1);
}

#if defined(FREECODER_HAVE_CURL)

TEST(HttpServer, ServesRequestsOverTcp) {
  Router router;
  router.get("/health", [](const Request&) { return Response::json(200, {{"status", "ok"}}); });
  router.post("/v1/tools/:id/invoke", [](const Request& request) {
    const json body = request.json().value_or(json::object());
    return Response::json(
        200, {{"id", request.params.at("id")}, {"input", body.value("input", json::object())}});
  });

  HttpServer server(ServerOptions{.host = "127.0.0.1", .port = 0, .threads = 2}, std::move(router));
  ASSERT_TRUE(server.start().has_value());
  ASSERT_NE(server.port(), 0);

  agent::CurlHttpClient http;
  Client client(server.url(), http);

  auto health = client.health();
  ASSERT_TRUE(health.has_value()) << health.error().message();
  EXPECT_EQ(health->at("status"), "ok");

  const json input{{"hello", "world"}};
  auto invoked = client.invoke_tool("widget", input);
  ASSERT_TRUE(invoked.has_value()) << invoked.error().message();
  EXPECT_EQ(invoked->at("id"), "widget");
  EXPECT_EQ(invoked->at("input").at("hello"), "world");

  server.stop();
}

TEST(HttpServer, StreamsServerSentEvents) {
  Router router;
  router.get("/v1/events", [](const Request&) {
    Response response;
    response.status = 200;
    response.headers.push_back({"Content-Type", "text/event-stream"});
    response.stream = [](Stream& out) {
      for (int i = 0; i < 3; ++i) {
        if (!out.write("data: {\"n\": " + std::to_string(i) + "}\n\n")) {
          return;
        }
      }
    };
    return response;
  });

  HttpServer server(ServerOptions{.host = "127.0.0.1", .port = 0, .threads = 2}, std::move(router));
  ASSERT_TRUE(server.start().has_value());

  agent::CurlHttpClient http;
  Client client(server.url(), http);

  std::vector<int> received;
  auto status = client.subscribe_events([&](const json& event) {
    received.push_back(event.at("n").get<int>());
    return true;
  });
  ASSERT_TRUE(status.has_value()) << status.error().message();
  EXPECT_EQ(received, (std::vector<int>{0, 1, 2}));
  server.stop();
}

TEST(HttpServer, UnknownEndpointReturns404) {
  Router router;
  router.get("/health", [](const Request&) { return Response::json(200, json::object()); });
  HttpServer server(ServerOptions{.host = "127.0.0.1", .port = 0}, std::move(router));
  ASSERT_TRUE(server.start().has_value());

  agent::CurlHttpClient http;
  Client client(server.url(), http);
  auto result = client.list_tools();
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().code(), core::ErrorCode::NotFound);

  server.stop();
}

TEST(HttpServer, RequiresBearerTokenWhenConfigured) {
  Router router;
  router.get("/health", [](const Request&) { return Response::json(200, {{"status", "ok"}}); });
  router.get("/v1/tools",
             [](const Request&) { return Response::json(200, {{"tools", json::array()}}); });

  ServerOptions options;
  options.host = "127.0.0.1";
  options.port = 0;
  options.auth_token = "s3cr3t";
  HttpServer server(options, std::move(router));
  ASSERT_TRUE(server.start().has_value());

  agent::CurlHttpClient http;
  Client client(server.url(), http);

  // Health is exempt from auth.
  EXPECT_TRUE(client.health().has_value());

  // Missing/incorrect token is rejected.
  auto denied = client.list_tools();
  ASSERT_FALSE(denied.has_value());
  EXPECT_EQ(denied.error().code(), core::ErrorCode::Unauthenticated);

  client.set_token("wrong");
  EXPECT_FALSE(client.list_tools().has_value());

  // Correct token is accepted.
  client.set_token("s3cr3t");
  auto allowed = client.list_tools();
  ASSERT_TRUE(allowed.has_value()) << allowed.error().message();
  EXPECT_TRUE(allowed->at("tools").is_array());

  server.stop();
}

#endif  // FREECODER_HAVE_CURL

}  // namespace
}  // namespace freecoder::server