#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "freecoder/core/cancellation.hpp"
#include "freecoder/core/result.hpp"

namespace freecoder::server {

/// A single HTTP header (request or response).
struct Header {
  std::string name;
  std::string value;
};

/// An inbound HTTP request.
struct Request {
  std::string method;
  std::string path;   ///< Path with the query string removed.
  std::string query;  ///< Raw query string (without '?').
  std::vector<Header> headers;
  std::string body;
  std::unordered_map<std::string, std::string> params;  ///< Router path params.

  [[nodiscard]] std::string header(std::string_view name) const;
  [[nodiscard]] std::unordered_map<std::string, std::string> query_params() const;

  /// Parse the body as JSON. Returns `InvalidArgument` on failure.
  [[nodiscard]] core::Result<nlohmann::json> json() const;
};

/// A writer for streaming responses (e.g. server-sent events).
class Stream {
 public:
  virtual ~Stream() = default;

  /// Write a chunk and flush. Returns `false` once the client has disconnected.
  virtual bool write(std::string_view data) = 0;
};

/// An outbound HTTP response. When `stream` is set, `body` is ignored and the
/// server writes headers, then hands `stream` a `Stream` to produce data.
struct Response {
  int status = 200;
  std::vector<Header> headers;
  std::string body;
  std::function<void(Stream&)> stream;

  static Response json(int status, const nlohmann::json& value);
  static Response text(int status, std::string body);
  static Response error(int status, std::string message);
};

using Handler = std::function<Response(const Request&)>;

/// A simple method + pattern router. Patterns may contain `:name` segments,
/// e.g. `/v1/tools/:id/invoke`.
class Router {
 public:
  void add(std::string method, std::string pattern, Handler handler);
  void get(std::string pattern, Handler handler);
  void post(std::string pattern, Handler handler);

  /// Match and dispatch. Fills `request.params` for path parameters.
  [[nodiscard]] Response dispatch(Request& request) const;

  [[nodiscard]] bool empty() const noexcept { return routes_.empty(); }

 private:
  struct Route {
    std::string method;
    std::vector<std::string> segments;
    Handler handler;
  };
  std::vector<Route> routes_;
};

struct ServerOptions {
  std::string host = "127.0.0.1";
  std::uint16_t port = 0;  ///< 0 selects an ephemeral port.
  int threads = 4;
  std::size_t max_body_bytes = std::size_t{8} * 1024 * 1024;

  /// When non-empty, every request except `GET /health` must carry
  /// `Authorization: Bearer <auth_token>`.
  std::string auth_token;

  /// Optional token cancelled on `stop()` so long-lived handlers (e.g. SSE
  /// streams) can unblock. Callers that build the router first can share one.
  std::shared_ptr<core::CancellationSource> cancellation;
};

/// A minimal, dependency-free HTTP/1.1 server built on POSIX sockets.
///
/// Supports GET and POST, `Content-Length` bodies, and streaming responses
/// (used for server-sent events). Connections are handled by a small thread
/// pool. Not intended to be exposed directly to the public internet.
class HttpServer {
 public:
  HttpServer(ServerOptions options, Router router);
  ~HttpServer();

  HttpServer(const HttpServer&) = delete;
  HttpServer& operator=(const HttpServer&) = delete;

  /// Bind, listen and begin accepting connections.
  core::Status start();

  /// Stop accepting and wait for in-flight handlers to finish. Idempotent.
  void stop();

  [[nodiscard]] std::uint16_t port() const noexcept;
  [[nodiscard]] std::string url() const;
  [[nodiscard]] bool running() const noexcept;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace freecoder::server