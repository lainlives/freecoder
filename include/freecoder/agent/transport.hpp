#pragma once

#include <chrono>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "freecoder/core/cancellation.hpp"
#include "freecoder/core/result.hpp"

namespace freecoder::agent {

/// A single HTTP header.
struct HttpHeader {
  std::string name;
  std::string value;
};

/// An HTTP request. Defaults are tuned for JSON API calls.
struct HttpRequest {
  std::string method = "POST";
  std::string url;
  std::vector<HttpHeader> headers;
  std::string body;
  std::chrono::milliseconds connect_timeout{10000};
  std::chrono::milliseconds timeout{120000};
  bool follow_redirects = true;
};

/// An HTTP response. `error` is set only for transport-level failures; HTTP
/// error statuses populate `status` and `body` normally.
struct HttpResponse {
  long status = 0;
  std::string body;
  std::vector<HttpHeader> headers;
  std::string error;

  [[nodiscard]] bool transport_ok() const noexcept { return error.empty(); }

  [[nodiscard]] bool ok() const noexcept { return error.empty() && status >= 200 && status < 300; }

  /// First value of the named header (case-insensitive), if present.
  [[nodiscard]] std::string header(std::string_view name) const;
};

/// A pluggable HTTP transport. Implementations must be thread-safe.
class HttpClient {
 public:
  /// Receives a chunk of the response body. Return `false` to abort the
  /// transfer early.
  using ChunkSink = std::function<bool(std::string_view)>;

  HttpClient() = default;
  virtual ~HttpClient() = default;

  HttpClient(const HttpClient&) = delete;
  HttpClient& operator=(const HttpClient&) = delete;

  /// Perform a request. When `sink` is set the body is delivered incrementally
  /// and `HttpResponse::body` may be empty. `cancellation` aborts the transfer.
  [[nodiscard]] virtual core::Result<HttpResponse> perform(
      const HttpRequest& request, const ChunkSink& sink = {},
      core::CancellationToken cancellation = {}) = 0;
};

#if defined(FREECODER_HAVE_CURL)

/// A libcurl-backed transport.
class CurlHttpClient final : public HttpClient {
 public:
  CurlHttpClient();
  ~CurlHttpClient() override;

  [[nodiscard]] core::Result<HttpResponse> perform(
      const HttpRequest& request, const ChunkSink& sink = {},
      core::CancellationToken cancellation = {}) override;

 private:
  void* curl_ = nullptr;  // CURL*
};

/// True when the process-wide libcurl state was initialized successfully.
[[nodiscard]] bool curl_available() noexcept;

#endif  // FREECODER_HAVE_CURL

}  // namespace freecoder::agent