#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "freecoder/core/cancellation.hpp"
#include "freecoder/core/config.hpp"
#include "freecoder/core/result.hpp"

namespace freecoder::agent {
class HttpClient;
}  // namespace freecoder::agent

namespace freecoder::github {

using json = nlohmann::json;

/// Configuration for the GitHub integration.
///
/// Resolved from the `github` section of the layered config document, e.g.
///
/// ```jsonc
/// {
///   "github": {
///     "enabled": true,
///     "app_id": 5355785,
///     "client_id": "Iv1.xxxxxxxx",
///     "client_secret": "…",          // optional; used for token exchange/refresh
///     "token": "ghu_…",              // optional; pre-seeded token for CI
///     "docs_dir": "no-commit/github" // optional; scraped REST API reference
///   }
/// }
/// ```
///
/// Every field is also settable through environment variables using the
/// standard `FREECODER__GITHUB__CLIENT_ID` convention.
struct GitHubConfig {
  /// Master switch. When false no GitHub tools are registered.
  bool enabled = false;

  /// GitHub App id. Defaults to the freecoder app.
  std::int64_t app_id = 5355785;

  /// OAuth client id of the GitHub App (required for device flow).
  std::string client_id;

  /// OAuth client secret. Not required for the device flow itself, but required
  /// for refresh/rotation exchanges.
  std::string client_secret;

  /// Optional pre-seeded user access token (skips the device flow).
  std::string token;

  /// Optional OAuth scopes to request (GitHub Apps use app permissions, so this
  /// is normally left empty).
  std::string scope;

  /// REST API base URL.
  std::string api_url = "https://api.github.com";

  /// OAuth/web base URL used by the device flow.
  std::string oauth_url = "https://github.com";

  /// Where the cached access token is stored. Empty selects the default
  /// (`$XDG_CONFIG_HOME/freecoder/github-token.json`).
  std::string token_path;

  /// Directory holding the scraped GitHub REST API docs. Empty selects
  /// `<cwd>/no-commit/github`.
  std::string docs_dir;

  /// How long `github.auth.complete` waits for the user to authorize.
  int poll_timeout_seconds = 120;

  /// Build a config from a layered config document, applying defaults.
  [[nodiscard]] static GitHubConfig from_config(const core::Config& config);
};

/// The response to a device-authorization request.
struct DeviceCode {
  std::string device_code;                ///< Opaque code used to poll for a token.
  std::string user_code;                  ///< Code the user enters in the browser.
  std::string verification_uri;           ///< URL the user visits.
  std::string verification_uri_complete;  ///< URL with the code pre-filled.
  int expires_in = 900;                   ///< Seconds until the code expires.
  int interval = 5;                       ///< Minimum polling interval, seconds.
};

/// An OAuth access token.
struct AuthToken {
  std::string access_token;
  std::string token_type = "bearer";
  std::string scope;

  [[nodiscard]] bool empty() const noexcept { return access_token.empty(); }
};

/// Outcome of a single device-flow poll.
enum class PollState {
  Success,   ///< The user authorized; `token` is set.
  Pending,   ///< The user has not authorized yet.
  SlowDown,  ///< Poll less frequently; `interval` carries the suggestion.
  Expired,   ///< The device code expired.
  Denied,    ///< The user denied the request.
  Error,     ///< A transport or protocol error occurred.
};

struct PollResult {
  PollState state = PollState::Error;
  AuthToken token;
  std::string message;
  int interval = 0;
};

/// GitHub App device-flow authentication with a disk-backed token cache.
///
/// The flow is three steps:
///   1. `begin()` fetches a device + user code.
///   2. The user visits `verification_uri` and enters `user_code`.
///   3. `wait()` (or repeated `poll()`) yields the access token, which is then
///      cached to disk.
class GitHubAuth {
 public:
  GitHubAuth(GitHubConfig config, agent::HttpClient& http);

  /// Request a device code. Stores it as the pending authorization.
  [[nodiscard]] core::Result<DeviceCode> begin(core::CancellationToken cancellation = {});

  /// Poll once for a token. On success the token is cached and stored.
  [[nodiscard]] PollResult poll(const DeviceCode& code, core::CancellationToken cancellation = {});

  /// Poll until the user authorizes, the code expires, or `timeout` elapses.
  [[nodiscard]] core::Result<AuthToken> wait(const DeviceCode& code,
                                             std::chrono::milliseconds timeout,
                                             core::CancellationToken cancellation = {});

  /// The most recent pending device code, if any.
  [[nodiscard]] const std::optional<DeviceCode>& pending() const noexcept { return pending_; }

  [[nodiscard]] bool authenticated() const noexcept { return !token_.empty(); }
  [[nodiscard]] const AuthToken& token() const noexcept { return token_; }
  void set_token(AuthToken token);

  /// The effective token cache path.
  [[nodiscard]] std::string token_path() const;

  /// Load a token from the cache path, if present. Returns `NotFound` when the
  /// file is absent; other I/O or parse errors surface their own code.
  [[nodiscard]] core::Status load_cached();

  /// Persist the current token to the cache path with owner-only permissions.
  [[nodiscard]] core::Status save() const;

  /// Clear the in-memory token and delete the cache file.
  [[nodiscard]] core::Status logout();

  [[nodiscard]] const GitHubConfig& config() const noexcept { return config_; }

 private:
  [[nodiscard]] core::Result<json> post_form(
      const std::string& url, const std::vector<std::pair<std::string, std::string>>& fields,
      core::CancellationToken cancellation);

  GitHubConfig config_;
  agent::HttpClient& http_;
  AuthToken token_;
  std::optional<DeviceCode> pending_;
};

/// A raw GitHub REST API response.
struct GitHubResponse {
  long status = 0;
  json data;        ///< Parsed JSON body, or the raw string when not JSON.
  std::string raw;  ///< The untouched response body.

  [[nodiscard]] bool ok() const noexcept { return status >= 200 && status < 300; }
};

/// A thin, authenticated wrapper over the GitHub REST API.
class GitHubClient {
 public:
  GitHubClient(const GitHubConfig& config, const GitHubAuth& auth, agent::HttpClient& http);

  /// Perform a request. `query` values are URL-encoded; `body` is serialized as
  /// JSON. HTTP error statuses are returned (not raised) so callers can inspect
  /// the API error payload; transport failures yield an error `Result`.
  [[nodiscard]] core::Result<GitHubResponse> request(
      std::string_view method, std::string_view path,
      const std::vector<std::pair<std::string, std::string>>& query = {},
      const std::optional<json>& body = std::nullopt,
      core::CancellationToken cancellation = {}) const;

 private:
  const GitHubConfig& config_;
  const GitHubAuth& auth_;
  agent::HttpClient& http_;
};

/// Percent-encode a string for use in a URL query or form body.
[[nodiscard]] std::string url_encode(std::string_view value);

}  // namespace freecoder::github
