#include "freecoder/sdk/builtin_web.hpp"

#include <cctype>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>

#include "freecoder/agent/transport.hpp"
#include "freecoder/plugin/registry.hpp"
#include "freecoder/plugin/tool.hpp"
#include "freecoder/version.hpp"

namespace freecoder::sdk {
namespace {

using nlohmann::json;

[[nodiscard]] core::Result<std::string> require_string(const json& input, std::string_view field) {
  if (!input.is_object() || !input.contains(field) || !input.at(field).is_string()) {
    return core::fail(core::ErrorCode::InvalidArgument,
                      "expected a string field '" + std::string(field) + "'");
  }
  return input.at(field).get<std::string>();
}

[[nodiscard]] bool ci_starts_with(std::string_view text, std::size_t pos, std::string_view needle) {
  if (pos + needle.size() > text.size()) {
    return false;
  }
  for (std::size_t i = 0; i < needle.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(text[pos + i])) !=
        std::tolower(static_cast<unsigned char>(needle[i]))) {
      return false;
    }
  }
  return true;
}

[[nodiscard]] std::size_t find_ci(std::string_view text, std::string_view needle,
                                  std::size_t from) {
  for (std::size_t i = from; i + needle.size() <= text.size(); ++i) {
    if (ci_starts_with(text, i, needle)) {
      return i;
    }
  }
  return std::string_view::npos;
}

/// Remove `<open>…<close>` blocks (case-insensitive), e.g. script/style.
void remove_block(std::string& html, std::string_view open, std::string_view close) {
  std::size_t pos = 0;
  while ((pos = find_ci(html, open, pos)) != std::string::npos) {
    const std::size_t end = find_ci(html, close, pos + open.size());
    if (end == std::string::npos) {
      html.erase(pos);
      return;
    }
    html.erase(pos, end + close.size() - pos);
  }
}

void decode_entities(std::string& text) {
  constexpr std::pair<std::string_view, std::string_view> kEntities[] = {
      {"&amp;", "&"}, {"&lt;", "<"},   {"&gt;", ">"},   {"&quot;", "\""},
      {"&#39;", "'"}, {"&apos;", "'"}, {"&nbsp;", " "},
  };
  for (const auto& [from, to] : kEntities) {
    std::size_t pos = 0;
    while ((pos = text.find(from, pos)) != std::string::npos) {
      text.replace(pos, from.size(), to);
      pos += to.size();
    }
  }
}

/// A lightweight HTML→text conversion: drop script/style, strip tags, decode a
/// few entities, and collapse runs of whitespace.
[[nodiscard]] std::string html_to_text(std::string html) {
  remove_block(html, "<script", "</script>");
  remove_block(html, "<style", "</style>");

  std::string text;
  text.reserve(html.size());
  bool in_tag = false;
  for (const char c : html) {
    if (c == '<') {
      in_tag = true;
      continue;
    }
    if (c == '>') {
      in_tag = false;
      text += ' ';
      continue;
    }
    if (!in_tag) {
      text += c;
    }
  }
  decode_entities(text);

  std::string out;
  out.reserve(text.size());
  bool prev_space = false;
  bool prev_newline = false;
  for (const char c : text) {
    if (c == '\n') {
      if (prev_newline) {
        continue;
      }
      out += '\n';
      prev_newline = true;
      prev_space = false;
      continue;
    }
    if (c == ' ' || c == '\t' || c == '\r') {
      if (prev_space || prev_newline) {
        continue;
      }
      out += ' ';
      prev_space = true;
      continue;
    }
    out += c;
    prev_space = false;
    prev_newline = false;
  }
  return out;
}

core::Result<plugin::ToolResult> webfetch(agent::HttpClient& http, const json& input) {
  auto url = require_string(input, "url");
  if (!url) {
    return std::unexpected(url.error());
  }
  const std::string format = input.value("format", std::string{"text"});
  std::size_t max_bytes = 200000;
  if (input.contains("max_bytes") && input.at("max_bytes").is_number_unsigned()) {
    max_bytes = input.at("max_bytes").get<std::size_t>();
  }

  agent::HttpRequest request;
  request.method = "GET";
  request.url = *url;
  request.connect_timeout = std::chrono::milliseconds{10000};
  request.timeout = std::chrono::milliseconds{30000};
  request.follow_redirects = true;
  request.headers.push_back({"User-Agent", std::string("freecoder/") + freecoder::kVersion});
  request.headers.push_back(
      {"Accept", "text/html,application/xhtml+xml,text/plain;q=0.9,*/*;q=0.8"});

  auto response = http.perform(request);
  if (!response) {
    return std::unexpected(response.error());
  }
  if (!response->transport_ok()) {
    return core::fail(core::ErrorCode::Unavailable, "request failed: " + response->error);
  }
  if (response->status < 200 || response->status >= 300) {
    return core::fail(core::ErrorCode::Unavailable,
                      "HTTP " + std::to_string(response->status) + " for " + *url);
  }

  bool truncated = false;
  std::string body = response->body;
  if (body.size() > max_bytes) {
    body.resize(max_bytes);
    truncated = true;
  }
  const std::string content_type = response->header("Content-Type");
  const std::string content =
      (format != "html" && format != "raw" && content_type.find("html") != std::string::npos)
          ? html_to_text(body)
          : body;

  json out = {{"url", *url},
              {"status", response->status},
              {"content_type", content_type},
              {"content", content},
              {"truncated", truncated}};
  return plugin::ToolResult{.output = std::move(out), .truncated = truncated};
}

}  // namespace

core::Status register_web_tools(plugin::ToolRegistry& registry, agent::HttpClient& http) {
  plugin::ToolDescriptor descriptor;
  descriptor.id = "web.fetch";
  descriptor.name = "Fetch URL";
  descriptor.description = "Fetch a URL over HTTP(S) and return its text content.";
  descriptor.input_schema = {
      {"type", "object"},
      {"properties",
       {{"url", {{"type", "string"}}},
        {"format", {{"type", "string"}}},
        {"max_bytes", {{"type", "integer"}}}}},
      {"required", json::array({"url"})},
  };
  descriptor.capabilities = {"net"};
  return registry.add(plugin::make_tool(
      std::move(descriptor),
      [&http](const json& input, plugin::ToolContext&) { return webfetch(http, input); }));
}

}  // namespace freecoder::sdk
