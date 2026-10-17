#include "freecoder/server/client.hpp"

#include <string>
#include <utility>

#include "freecoder/core/log.hpp"

namespace freecoder::server {
namespace {

using nlohmann::json;

[[nodiscard]] core::ErrorCode code_for_status(long status) {
  if (status == 400) {
    return core::ErrorCode::InvalidArgument;
  }
  if (status == 401) {
    return core::ErrorCode::Unauthenticated;
  }
  if (status == 403) {
    return core::ErrorCode::PermissionDenied;
  }
  if (status == 404) {
    return core::ErrorCode::NotFound;
  }
  if (status == 409) {
    return core::ErrorCode::AlreadyExists;
  }
  if (status == 429) {
    return core::ErrorCode::ResourceExhausted;
  }
  if (status >= 500) {
    return core::ErrorCode::Unavailable;
  }
  return core::ErrorCode::Unknown;
}

[[nodiscard]] std::string trim(std::string_view value) {
  const auto first = value.find_first_not_of(" \t");
  if (first == std::string_view::npos) {
    return {};
  }
  const auto last = value.find_last_not_of(" \t");
  return std::string(value.substr(first, last - first + 1));
}

}  // namespace

Client::Client(std::string base_url, agent::HttpClient& http, std::chrono::milliseconds timeout)
    : base_url_(std::move(base_url)), http_(http), timeout_(timeout) {
  while (!base_url_.empty() && base_url_.back() == '/') {
    base_url_.pop_back();
  }
}

core::Result<json> Client::request(std::string_view method, std::string_view path, const json* body,
                                   core::CancellationToken cancellation) {
  agent::HttpRequest http_request;
  http_request.method = std::string(method);
  http_request.url = base_url_ + std::string(path);
  http_request.timeout = timeout_;
  http_request.headers.push_back({"Accept", "application/json"});
  if (!token_.empty()) {
    http_request.headers.push_back({"Authorization", "Bearer " + token_});
  }
  if (body != nullptr) {
    http_request.headers.push_back({"Content-Type", "application/json"});
    http_request.body = body->dump();
  }

  auto response = http_.perform(http_request, {}, cancellation);
  if (!response) {
    return std::unexpected(response.error());
  }

  json parsed = json::object();
  if (!response->body.empty()) {
    try {
      parsed = json::parse(response->body);
    } catch (const json::exception& e) {
      if (response->ok()) {
        return core::fail(core::ErrorCode::Internal,
                          std::string("invalid JSON response: ") + e.what());
      }
    }
  }

  if (!response->ok()) {
    std::string message = "HTTP " + std::to_string(response->status);
    if (parsed.is_object() && parsed.contains("error") && parsed["error"].is_string()) {
      message = parsed["error"].get<std::string>();
    } else if (!response->body.empty()) {
      message = response->body;
    }
    return core::fail(code_for_status(response->status), message);
  }
  return parsed;
}

core::Result<json> Client::health() {
  return request("GET", "/health", nullptr);
}

core::Result<json> Client::list_tools() {
  return request("GET", "/v1/tools", nullptr);
}

core::Result<json> Client::list_models() {
  return request("GET", "/v1/models", nullptr);
}

core::Result<json> Client::get_config() {
  return request("GET", "/v1/config", nullptr);
}

core::Result<json> Client::invoke_tool(std::string_view id, const json& input) {
  const json body{{"input", input}};
  return request("POST", "/v1/tools/" + std::string(id) + "/invoke", &body);
}

core::Result<json> Client::run_agent(const json& request_body,
                                     core::CancellationToken cancellation) {
  return request("POST", "/v1/agent/run", &request_body, cancellation);
}

core::Result<json> Client::create_session(const json& metadata) {
  const json body{{"metadata", metadata}};
  return request("POST", "/v1/sessions", &body);
}

core::Result<json> Client::list_sessions() {
  return request("GET", "/v1/sessions", nullptr);
}

core::Result<json> Client::session_messages(std::string_view id) {
  return request("GET", "/v1/sessions/" + std::string(id) + "/messages", nullptr);
}

core::Result<json> Client::session_events(std::string_view id) {
  return request("GET", "/v1/sessions/" + std::string(id) + "/events", nullptr);
}

core::Status Client::subscribe_events(const std::function<bool(const json&)>& on_event,
                                      std::string_view topic,
                                      core::CancellationToken cancellation) {
  agent::HttpRequest http_request;
  http_request.method = "GET";
  http_request.url = base_url_ + "/v1/events?topic=" + std::string(topic);
  http_request.timeout = std::chrono::milliseconds{0};  // no overall timeout
  http_request.headers.push_back({"Accept", "text/event-stream"});
  if (!token_.empty()) {
    http_request.headers.push_back({"Authorization", "Bearer " + token_});
  }

  std::string buffer;
  bool stopped = false;
  auto sink = [&](std::string_view chunk) -> bool {
    buffer.append(chunk);
    std::size_t pos = 0;
    while (true) {
      const auto nl = buffer.find('\n', pos);
      if (nl == std::string::npos) {
        break;
      }
      std::string line = buffer.substr(pos, nl - pos);
      pos = nl + 1;
      if (!line.empty() && line.back() == '\r') {
        line.pop_back();
      }
      if (line.empty() || line.front() == ':') {
        continue;
      }
      if (!line.starts_with("data:")) {
        continue;
      }
      try {
        const json event = json::parse(trim(line.substr(5)));
        if (!on_event(event)) {
          stopped = true;
          return false;
        }
      } catch (const json::exception& e) {
        // Ignore malformed SSE frames rather than aborting the stream.
        core::Log::logger()->debug("skipping malformed event frame: {}", e.what());
      }
    }
    buffer.erase(0, pos);
    return true;
  };

  auto response = http_.perform(http_request, sink, cancellation);
  if (stopped) {
    return {};
  }
  if (!response) {
    if (response.error().code() == core::ErrorCode::Cancelled) {
      return {};
    }
    return std::unexpected(response.error());
  }
  if (!response->ok()) {
    return core::fail(code_for_status(response->status),
                      "event stream failed with HTTP " + std::to_string(response->status));
  }
  return {};
}

}  // namespace freecoder::server