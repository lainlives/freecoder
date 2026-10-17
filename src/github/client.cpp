#include <chrono>
#include <string>
#include <utility>
#include <vector>

#include "freecoder/agent/transport.hpp"
#include "freecoder/github/github.hpp"
#include "freecoder/version.hpp"

namespace freecoder::github {
namespace {

[[nodiscard]] std::string user_agent(std::int64_t app_id) {
  return std::string(freecoder::kName) + "-github/" + freecoder::kVersion +
         " (app:" + std::to_string(app_id) + ")";
}

[[nodiscard]] std::string build_url(const GitHubConfig& config, std::string_view path,
                                    const std::vector<std::pair<std::string, std::string>>& query) {
  std::string url = config.api_url;
  if (!path.empty() && path.front() != '/') {
    url.push_back('/');
  }
  url.append(path);
  bool first = true;
  for (const auto& [key, value] : query) {
    url.push_back(first ? '?' : '&');
    first = false;
    url += url_encode(key);
    url.push_back('=');
    url += url_encode(value);
  }
  return url;
}

}  // namespace

GitHubClient::GitHubClient(const GitHubConfig& config, const GitHubAuth& auth,
                           agent::HttpClient& http)
    : config_(config), auth_(auth), http_(http) {}

core::Result<GitHubResponse> GitHubClient::request(
    std::string_view method, std::string_view path,
    const std::vector<std::pair<std::string, std::string>>& query, const std::optional<json>& body,
    core::CancellationToken cancellation) const {
  agent::HttpRequest request;
  request.method = std::string(method);
  request.url = build_url(config_, path, query);
  request.headers.push_back({"Accept", "application/vnd.github+json"});
  request.headers.push_back({"X-GitHub-Api-Version", "2022-11-28"});
  request.headers.push_back({"User-Agent", user_agent(config_.app_id)});
  if (auth_.authenticated()) {
    request.headers.push_back({"Authorization", "Bearer " + auth_.token().access_token});
  }
  if (body.has_value()) {
    request.body = body->dump();
    request.headers.push_back({"Content-Type", "application/json"});
  }
  request.connect_timeout = std::chrono::milliseconds{15000};
  request.timeout = std::chrono::milliseconds{60000};
  request.follow_redirects = true;

  auto response = http_.perform(request, {}, cancellation);
  if (!response) {
    return std::unexpected(response.error());
  }
  if (!response->transport_ok()) {
    return core::fail(core::ErrorCode::Unavailable, "request failed: " + response->error);
  }

  GitHubResponse out;
  out.status = response->status;
  out.raw = response->body;
  if (response->body.empty()) {
    out.data = json::object();
  } else {
    try {
      out.data = json::parse(response->body);
    } catch (const json::exception&) {
      out.data = response->body;  // Non-JSON (e.g. a plain-text error page).
    }
  }
  return out;
}

}  // namespace freecoder::github
