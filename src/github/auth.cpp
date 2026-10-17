#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <thread>

#include "freecoder/agent/transport.hpp"
#include "freecoder/core/log.hpp"
#include "freecoder/github/github.hpp"
#include "freecoder/version.hpp"

namespace freecoder::github {
namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

[[nodiscard]] std::string user_agent(std::int64_t app_id) {
  return std::string(freecoder::kName) + "-github/" + freecoder::kVersion +
         " (app:" + std::to_string(app_id) + ")";
}

[[nodiscard]] std::string form_encode(
    const std::vector<std::pair<std::string, std::string>>& fields) {
  std::string out;
  bool first = true;
  for (const auto& [key, value] : fields) {
    if (!first) {
      out.push_back('&');
    }
    first = false;
    out += url_encode(key);
    out.push_back('=');
    out += url_encode(value);
  }
  return out;
}

[[nodiscard]] std::string default_config_dir() {
  if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg != nullptr && *xdg != '\0') {
    return std::string(xdg) + "/freecoder";
  }
  if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0') {
    return std::string(home) + "/.config/freecoder";
  }
  return {};
}

/// Read an optional string from a config document.
[[nodiscard]] std::string cfg_string(const core::Config& config, std::string_view path,
                                     std::string_view fallback) {
  if (auto value = config.find(path); value && value->is_string()) {
    return value->get<std::string>();
  }
  return std::string(fallback);
}

/// Interpret a JSON value as a boolean, tolerating the numeric and string forms
/// that show up in environment variables (`1`, `"true"`, `"yes"`, …).
[[nodiscard]] bool to_bool(const json& value, bool fallback) {
  if (value.is_boolean()) {
    return value.get<bool>();
  }
  if (value.is_number()) {
    return value.get<double>() != 0.0;
  }
  if (value.is_string()) {
    std::string text = value.get<std::string>();
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (text == "1" || text == "true" || text == "yes" || text == "on") {
      return true;
    }
    if (text == "0" || text == "false" || text == "no" || text == "off" || text.empty()) {
      return false;
    }
  }
  return fallback;
}

}  // namespace

std::string url_encode(std::string_view value) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(value.size() * 3);
  for (const char raw : value) {
    const auto c = static_cast<unsigned char>(raw);
    if (std::isalnum(c) != 0 || c == '-' || c == '_' || c == '.' || c == '~') {
      out.push_back(static_cast<char>(c));
    } else {
      out.push_back('%');
      out.push_back(kHex[c >> 4]);
      out.push_back(kHex[c & 0x0F]);
    }
  }
  return out;
}

GitHubConfig GitHubConfig::from_config(const core::Config& config) {
  GitHubConfig cfg;
  if (auto value = config.find("github.enabled"); value) {
    cfg.enabled = to_bool(*value, cfg.enabled);
  }
  if (auto value = config.find("github.app_id");
      value && (value->is_number_integer() || value->is_number_unsigned())) {
    cfg.app_id = value->get<std::int64_t>();
  }
  cfg.client_id = cfg_string(config, "github.client_id", "");
  cfg.client_secret = cfg_string(config, "github.client_secret", "");
  cfg.token = cfg_string(config, "github.token", "");
  cfg.scope = cfg_string(config, "github.scope", "");
  cfg.api_url = cfg_string(config, "github.api_url", "https://api.github.com");
  cfg.oauth_url = cfg_string(config, "github.oauth_url", "https://github.com");
  cfg.token_path = cfg_string(config, "github.token_path", "");
  cfg.docs_dir = cfg_string(config, "github.docs_dir", "");
  if (auto value = config.find("github.poll_timeout_seconds");
      value && value->is_number_integer()) {
    const int seconds = value->get<int>();
    if (seconds > 0) {
      cfg.poll_timeout_seconds = seconds;
    }
  }

  // Trim a trailing slash from base URLs so path joins stay correct.
  auto strip_slash = [](std::string& url) {
    while (!url.empty() && url.back() == '/') {
      url.pop_back();
    }
  };
  strip_slash(cfg.api_url);
  strip_slash(cfg.oauth_url);
  return cfg;
}

GitHubAuth::GitHubAuth(GitHubConfig config, agent::HttpClient& http)
    : config_(std::move(config)), http_(http) {
  if (!config_.token.empty()) {
    AuthToken token;
    token.access_token = config_.token;
    token_ = std::move(token);
  }
}

core::Result<json> GitHubAuth::post_form(
    const std::string& url, const std::vector<std::pair<std::string, std::string>>& fields,
    core::CancellationToken cancellation) {
  agent::HttpRequest request;
  request.method = "POST";
  request.url = url;
  request.headers.push_back({"Accept", "application/json"});
  request.headers.push_back({"Content-Type", "application/x-www-form-urlencoded"});
  request.headers.push_back({"User-Agent", user_agent(config_.app_id)});
  request.body = form_encode(fields);
  request.connect_timeout = std::chrono::milliseconds{15000};
  request.timeout = std::chrono::milliseconds{30000};

  auto response = http_.perform(request, {}, cancellation);
  if (!response) {
    return std::unexpected(response.error());
  }
  if (!response->transport_ok()) {
    return core::fail(core::ErrorCode::Unavailable, "request failed: " + response->error);
  }
  if (response->status < 200 || response->status >= 300) {
    return core::fail(core::ErrorCode::Unavailable,
                      "HTTP " + std::to_string(response->status) + " from " + url);
  }
  try {
    return json::parse(response->body);
  } catch (const json::exception& e) {
    return core::fail(core::ErrorCode::Unavailable,
                      std::string("could not parse OAuth response: ") + e.what());
  }
}

core::Result<DeviceCode> GitHubAuth::begin(core::CancellationToken cancellation) {
  if (config_.client_id.empty()) {
    return core::fail(core::ErrorCode::FailedPrecondition,
                      "github.client_id is not configured; set it in config or the "
                      "FREEDCODER__GITHUB__CLIENT_ID environment variable");
  }

  std::vector<std::pair<std::string, std::string>> fields = {{"client_id", config_.client_id}};
  if (!config_.scope.empty()) {
    fields.emplace_back("scope", config_.scope);
  }

  auto parsed = post_form(config_.oauth_url + "/login/device/code", fields, cancellation);
  if (!parsed) {
    return std::unexpected(parsed.error());
  }
  if (parsed->contains("error")) {
    return core::fail(core::ErrorCode::Unauthenticated,
                      "device code request rejected: " +
                          parsed->value("error_description", parsed->value("error", "unknown")));
  }

  DeviceCode code;
  code.device_code = parsed->value("device_code", "");
  code.user_code = parsed->value("user_code", "");
  code.verification_uri = parsed->value("verification_uri", "");
  code.verification_uri_complete = parsed->value("verification_uri_complete", "");
  code.expires_in = parsed->value("expires_in", 900);
  code.interval = parsed->value("interval", 5);
  if (code.device_code.empty()) {
    return core::fail(core::ErrorCode::Internal, "device code response missing device_code");
  }
  pending_ = code;
  return code;
}

PollResult GitHubAuth::poll(const DeviceCode& code, core::CancellationToken cancellation) {
  PollResult result;

  auto parsed = post_form(config_.oauth_url + "/login/oauth/access_token",
                          {{"client_id", config_.client_id},
                           {"device_code", code.device_code},
                           {"grant_type", "urn:ietf:params:oauth:grant-type:device_code"}},
                          cancellation);
  if (!parsed) {
    result.state = PollState::Error;
    result.message = parsed.error().message();
    return result;
  }

  if (parsed->contains("access_token")) {
    AuthToken token;
    token.access_token = parsed->value("access_token", "");
    token.token_type = parsed->value("token_type", "bearer");
    token.scope = parsed->value("scope", "");
    if (token.access_token.empty()) {
      result.state = PollState::Error;
      result.message = "token response missing access_token";
      return result;
    }
    token_ = token;
    pending_.reset();
    if (auto saved = save(); !saved) {
      core::Log::logger()->warn("could not persist GitHub token: {}", saved.error().message());
    }
    result.state = PollState::Success;
    result.token = token;
    return result;
  }

  const std::string error = parsed->value("error", "");
  result.message = parsed->value("error_description", error);
  if (error == "authorization_pending") {
    result.state = PollState::Pending;
  } else if (error == "slow_down") {
    result.state = PollState::SlowDown;
    result.interval = parsed->value("interval", code.interval + 5);
  } else if (error == "expired_token") {
    result.state = PollState::Expired;
  } else if (error == "access_denied") {
    result.state = PollState::Denied;
  } else {
    result.state = PollState::Error;
    if (result.message.empty()) {
      result.message = "unexpected device-flow response";
    }
  }
  return result;
}

core::Result<AuthToken> GitHubAuth::wait(const DeviceCode& code, std::chrono::milliseconds timeout,
                                         core::CancellationToken cancellation) {
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  int interval = code.interval > 0 ? code.interval : 5;

  while (std::chrono::steady_clock::now() < deadline) {
    if (cancellation.is_cancelled()) {
      return core::fail(core::ErrorCode::Cancelled, "device-flow wait cancelled");
    }
    const PollResult result = poll(code, cancellation);
    switch (result.state) {
      case PollState::Success:
        return result.token;
      case PollState::Expired:
        return core::fail(core::ErrorCode::Timeout, "device code expired before authorization");
      case PollState::Denied:
        return core::fail(core::ErrorCode::PermissionDenied,
                          "authorization denied: " + result.message);
      case PollState::Error:
        return core::fail(core::ErrorCode::Unauthenticated, result.message);
      case PollState::SlowDown:
        if (result.interval > 0) {
          interval = result.interval;
        }
        [[fallthrough]];
      case PollState::Pending:
        break;
    }

    // Sleep in one-second slices so cancellation stays responsive.
    for (int elapsed = 0; elapsed < interval; ++elapsed) {
      if (std::chrono::steady_clock::now() >= deadline) {
        break;
      }
      if (cancellation.is_cancelled()) {
        return core::fail(core::ErrorCode::Cancelled, "device-flow wait cancelled");
      }
      std::this_thread::sleep_for(1s);
    }
  }
  return core::fail(core::ErrorCode::Timeout, "timed out waiting for device authorization");
}

void GitHubAuth::set_token(AuthToken token) {
  token_ = std::move(token);
}

std::string GitHubAuth::token_path() const {
  if (!config_.token_path.empty()) {
    return config_.token_path;
  }
  const std::string dir = default_config_dir();
  if (dir.empty()) {
    return "github-token.json";
  }
  return dir + "/github-token.json";
}

core::Status GitHubAuth::load_cached() {
  const std::string path = token_path();
  std::error_code ec;
  if (!fs::exists(path, ec)) {
    return core::fail(core::ErrorCode::NotFound, "no cached token at " + path);
  }
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    return core::fail(core::ErrorCode::Unavailable, "cannot open " + path);
  }
  std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
  json parsed;
  try {
    parsed = json::parse(text);
  } catch (const json::exception& e) {
    return core::fail(core::ErrorCode::InvalidArgument,
                      std::string("malformed token cache: ") + e.what());
  }
  AuthToken token;
  token.access_token = parsed.value("access_token", "");
  token.token_type = parsed.value("token_type", "bearer");
  token.scope = parsed.value("scope", "");
  if (token.access_token.empty()) {
    return core::fail(core::ErrorCode::InvalidArgument, "token cache has no access_token");
  }
  token_ = std::move(token);
  return {};
}

core::Status GitHubAuth::save() const {
  if (token_.empty()) {
    return core::fail(core::ErrorCode::FailedPrecondition, "no token to save");
  }
  const std::string path = token_path();
  std::error_code ec;
  const fs::path file(path);
  if (file.has_parent_path()) {
    fs::create_directories(file.parent_path(), ec);
    if (ec) {
      return core::fail(core::ErrorCode::Unavailable,
                        "cannot create token directory: " + ec.message());
    }
  }

  const json payload = {{"access_token", token_.access_token},
                        {"token_type", token_.token_type},
                        {"scope", token_.scope},
                        {"app_id", config_.app_id},
                        {"created_at", std::time(nullptr)}};

  // Write to a temporary file, then rename, so the cache is never half-written.
  const fs::path temp = file.string() + ".tmp";
  {
    std::ofstream output(temp, std::ios::binary | std::ios::trunc);
    if (!output) {
      return core::fail(core::ErrorCode::Unavailable, "cannot write " + temp.string());
    }
    output << payload.dump(2);
  }
#ifndef _WIN32
  fs::permissions(temp, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace,
                  ec);
#endif
  fs::rename(temp, file, ec);
  if (ec) {
    return core::fail(core::ErrorCode::Unavailable, "cannot finalize token cache: " + ec.message());
  }
  return {};
}

core::Status GitHubAuth::logout() {
  token_ = AuthToken{};
  pending_.reset();
  const std::string path = token_path();
  std::error_code ec;
  fs::remove(path, ec);
  if (ec) {
    return core::fail(core::ErrorCode::Unavailable, "cannot remove token cache: " + ec.message());
  }
  return {};
}

}  // namespace freecoder::github
