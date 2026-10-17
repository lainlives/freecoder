#include "freecoder/github/tools.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "freecoder/agent/transport.hpp"
#include "freecoder/core/log.hpp"
#include "freecoder/github/github.hpp"
#include "freecoder/plugin/registry.hpp"
#include "freecoder/plugin/tool.hpp"

namespace freecoder::github {
namespace {

namespace fs = std::filesystem;
using core::ErrorCode;
using core::Result;
using core::Status;
using nlohmann::json;
using plugin::ToolContext;
using plugin::ToolDescriptor;
using plugin::ToolResult;

/// Shared, long-lived state captured by every GitHub tool.
struct Integration {
  GitHubConfig config;
  GitHubAuth auth;
  GitHubClient client;

  Integration(GitHubConfig cfg, agent::HttpClient& http)
      : config(std::move(cfg)), auth(config, http), client(config, auth, http) {}
};

using IntegrationPtr = std::shared_ptr<Integration>;

[[nodiscard]] Result<std::string> require_string(const json& input, std::string_view field) {
  if (!input.is_object() || !input.contains(field) || !input.at(field).is_string()) {
    return core::fail(ErrorCode::InvalidArgument,
                      "expected a string field '" + std::string(field) + "'");
  }
  return input.at(field).get<std::string>();
}

/// Render a JSON scalar as a string for use in a query parameter.
[[nodiscard]] std::string scalar_to_string(const json& value) {
  if (value.is_string()) {
    return value.get<std::string>();
  }
  if (value.is_boolean()) {
    return value.get<bool>() ? "true" : "false";
  }
  if (value.is_number_integer()) {
    return std::to_string(value.get<long long>());
  }
  if (value.is_number_unsigned()) {
    return std::to_string(value.get<unsigned long long>());
  }
  if (value.is_number_float()) {
    return value.dump();
  }
  return value.dump();
}

void replace_all(std::string& haystack, std::string_view needle, std::string_view replacement) {
  if (needle.empty()) {
    return;
  }
  std::size_t pos = 0;
  while ((pos = haystack.find(needle, pos)) != std::string::npos) {
    haystack.replace(pos, needle.size(), replacement);
    pos += replacement.size();
  }
}

[[nodiscard]] Result<ToolResult> ensure_auth(const Integration& integration) {
  if (!integration.auth.authenticated()) {
    return core::fail(
        ErrorCode::Unauthenticated,
        "not authenticated with GitHub; call github.auth.begin then github.auth.complete");
  }
  return ToolResult{};
}

/// Wrap a `GitHubResponse` as a tool result.
[[nodiscard]] ToolResult to_tool_result(const GitHubResponse& response) {
  json output = {{"ok", response.ok()}, {"status", response.status}, {"data", response.data}};
  return ToolResult{.output = std::move(output)};
}

// ---------------------------------------------------------------------------
// Endpoint table: declarative REST tools.
// ---------------------------------------------------------------------------

struct QueryParam {
  std::string name;
  std::string description;
};

struct EndpointSpec {
  std::string id;
  std::string name;
  std::string description;
  std::string method;
  std::string path;
  std::vector<std::string> path_params;
  std::vector<QueryParam> query_params;
  bool with_body = false;
};

[[nodiscard]] json endpoint_schema(const EndpointSpec& spec) {
  json properties = json::object();
  json required = json::array();
  for (const auto& param : spec.path_params) {
    properties[param] = {{"type", "string"}};
    required.push_back(param);
  }
  for (const auto& param : spec.query_params) {
    properties[param.name] = {{"type", json::array({"string", "integer", "boolean", "number"})},
                              {"description", param.description}};
  }
  if (spec.with_body) {
    properties["body"] = {{"type", "object"},
                          {"description", "JSON request body sent verbatim to the GitHub API."}};
  }
  json schema = {{"type", "object"}, {"properties", std::move(properties)}};
  if (!required.empty()) {
    schema["required"] = std::move(required);
  }
  return schema;
}

[[nodiscard]] Result<ToolResult> invoke_endpoint(const Integration& integration,
                                                 const EndpointSpec& spec, const json& input,
                                                 const core::CancellationToken& cancellation) {
  if (auto auth = ensure_auth(integration); !auth) {
    return std::unexpected(auth.error());
  }

  std::string path = spec.path;
  for (const auto& param : spec.path_params) {
    auto value = require_string(input, param);
    if (!value) {
      return std::unexpected(value.error());
    }
    replace_all(path, "{" + param + "}", *value);
  }

  std::vector<std::pair<std::string, std::string>> query;
  for (const auto& param : spec.query_params) {
    if (input.contains(param.name) && !input.at(param.name).is_null()) {
      query.emplace_back(param.name, scalar_to_string(input.at(param.name)));
    }
  }

  std::optional<json> body;
  if (spec.with_body && input.contains("body") && !input.at("body").is_null()) {
    body = input.at("body");
  }

  auto response = integration.client.request(spec.method, path, query, body, cancellation);
  if (!response) {
    return std::unexpected(response.error());
  }
  return to_tool_result(*response);
}

// ---------------------------------------------------------------------------
// Auth tools.
// ---------------------------------------------------------------------------

Result<ToolResult> auth_status(Integration& integration, const json&) {
  const auto& auth = integration.auth;
  json output = {
      {"authenticated", auth.authenticated()},
      {"app_id", integration.config.app_id},
      {"client_id", integration.config.client_id},
      {"api_url", integration.config.api_url},
      {"oauth_url", integration.config.oauth_url},
      {"token_path", auth.token_path()},
      {"has_client_id", !integration.config.client_id.empty()},
  };
  if (auth.authenticated()) {
    output["scope"] = auth.token().scope;
    output["token_type"] = auth.token().token_type;
  }
  if (const auto& pending = auth.pending(); pending.has_value()) {
    output["pending_user_code"] = pending->user_code;
    output["pending_verification_uri"] = pending->verification_uri;
  }
  return ToolResult{.output = std::move(output)};
}

Result<ToolResult> auth_begin(Integration& integration, const json&,
                              const core::CancellationToken& cancellation) {
  auto code = integration.auth.begin(cancellation);
  if (!code) {
    return std::unexpected(code.error());
  }
  json output = {
      {"user_code", code->user_code},
      {"verification_uri", code->verification_uri},
      {"verification_uri_complete", code->verification_uri_complete},
      {"expires_in", code->expires_in},
      {"interval", code->interval},
      {"instructions",
       "Ask the user to open verification_uri and enter user_code, then call "
       "github.auth.complete."},
  };
  return ToolResult{.output = std::move(output)};
}

Result<ToolResult> auth_complete(Integration& integration, const json& input,
                                 const core::CancellationToken& cancellation) {
  const auto& pending = integration.auth.pending();
  if (!pending.has_value()) {
    return core::fail(ErrorCode::FailedPrecondition,
                      "no pending authorization; call github.auth.begin first");
  }
  int timeout_seconds = integration.config.poll_timeout_seconds;
  if (input.contains("timeout_seconds") && input.at("timeout_seconds").is_number_integer()) {
    const int requested = input.at("timeout_seconds").get<int>();
    if (requested > 0) {
      timeout_seconds = requested;
    }
  }

  auto token = integration.auth.wait(*pending, std::chrono::seconds{timeout_seconds}, cancellation);
  if (!token) {
    return std::unexpected(token.error());
  }
  json output = {{"authenticated", true},
                 {"scope", token->scope},
                 {"token_type", token->token_type},
                 {"token_path", integration.auth.token_path()}};
  return ToolResult{.output = std::move(output)};
}

Result<ToolResult> auth_logout(Integration& integration, const json&) {
  if (auto status = integration.auth.logout(); !status) {
    return std::unexpected(status.error());
  }
  return ToolResult{.output = {{"authenticated", false}}};
}

// ---------------------------------------------------------------------------
// Generic request tool.
// ---------------------------------------------------------------------------

Result<ToolResult> generic_request(const Integration& integration, const json& input,
                                   const core::CancellationToken& cancellation) {
  if (auto auth = ensure_auth(integration); !auth) {
    return std::unexpected(auth.error());
  }
  auto method = require_string(input, "method");
  if (!method) {
    return std::unexpected(method.error());
  }
  auto path = require_string(input, "path");
  if (!path) {
    return std::unexpected(path.error());
  }
  std::string upper = *method;
  std::transform(upper.begin(), upper.end(), upper.begin(),
                 [](unsigned char c) { return static_cast<char>(std::toupper(c)); });

  std::vector<std::pair<std::string, std::string>> query;
  if (input.contains("query") && input.at("query").is_object()) {
    for (const auto& [key, value] : input.at("query").items()) {
      query.emplace_back(key, scalar_to_string(value));
    }
  }
  std::optional<json> body;
  if (input.contains("body") && !input.at("body").is_null()) {
    body = input.at("body");
  }

  auto response = integration.client.request(upper, *path, query, body, cancellation);
  if (!response) {
    return std::unexpected(response.error());
  }
  return to_tool_result(*response);
}

// ---------------------------------------------------------------------------
// Documentation search tool.
// ---------------------------------------------------------------------------

[[nodiscard]] std::string lowercase(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return text;
}

[[nodiscard]] std::size_t count_occurrences(const std::string& haystack,
                                            const std::string& needle) {
  if (needle.empty()) {
    return 0;
  }
  std::size_t count = 0;
  std::size_t pos = 0;
  while ((pos = haystack.find(needle, pos)) != std::string::npos) {
    ++count;
    pos += needle.size();
  }
  return count;
}

Result<ToolResult> docs_search(const Integration& integration, const json& input) {
  auto query = require_string(input, "query");
  if (!query) {
    return std::unexpected(query.error());
  }
  std::string dir = integration.config.docs_dir;
  if (dir.empty()) {
    dir = "no-commit/github";
  }
  std::error_code ec;
  if (!fs::is_directory(dir, ec)) {
    return core::fail(ErrorCode::NotFound, "GitHub docs directory not found: " + dir +
                                               " (set github.docs_dir to the scraped docs path)");
  }
  int max_results = 5;
  if (input.contains("max_results") && input.at("max_results").is_number_integer()) {
    max_results = std::clamp(input.at("max_results").get<int>(), 1, 50);
  }

  const std::string needle = lowercase(*query);
  struct Hit {
    std::string file;
    std::string snippet;
    std::size_t matches = 0;
  };
  std::vector<Hit> hits;

  for (const auto& entry : fs::directory_iterator(dir, ec)) {
    if (ec) {
      break;
    }
    if (!entry.is_regular_file(ec)) {
      continue;
    }
    std::ifstream file(entry.path(), std::ios::binary);
    if (!file) {
      continue;
    }
    std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const std::string lowered = lowercase(content);
    const std::size_t matches = count_occurrences(lowered, needle);
    if (matches == 0) {
      continue;
    }
    const std::size_t at = lowered.find(needle);
    const std::size_t begin = at > 200 ? at - 200 : 0;
    const std::size_t length = std::min<std::size_t>(content.size() - begin, 400);
    hits.push_back({entry.path().filename().string(), content.substr(begin, length), matches});
  }

  std::sort(hits.begin(), hits.end(),
            [](const Hit& a, const Hit& b) { return a.matches > b.matches; });
  if (hits.size() > static_cast<std::size_t>(max_results)) {
    hits.resize(static_cast<std::size_t>(max_results));
  }

  json results = json::array();
  for (const auto& hit : hits) {
    results.push_back({{"file", hit.file}, {"matches", hit.matches}, {"snippet", hit.snippet}});
  }
  return ToolResult{.output = {{"dir", dir}, {"query", *query}, {"results", std::move(results)}}};
}

// ---------------------------------------------------------------------------
// Descriptor helpers.
// ---------------------------------------------------------------------------

[[nodiscard]] ToolDescriptor make_descriptor(std::string id, std::string name,
                                             std::string description, json schema) {
  ToolDescriptor descriptor;
  descriptor.id = std::move(id);
  descriptor.name = std::move(name);
  descriptor.description = std::move(description);
  descriptor.input_schema = std::move(schema);
  descriptor.capabilities = {"net", "github"};
  return descriptor;
}

[[nodiscard]] const std::vector<EndpointSpec>& endpoint_table() {
  static const std::vector<EndpointSpec> kEndpoints = {
      // -- Repositories -------------------------------------------------------
      {"github.repo.get",
       "Get repository",
       "Fetch a repository by owner and name.",
       "GET",
       "/repos/{owner}/{repo}",
       {"owner", "repo"},
       {},
       false},
      {"github.repo.list",
       "List repositories",
       "List repositories for the authenticated user.",
       "GET",
       "/user/repos",
       {},
       {{"per_page", "Results per page (max 100)"},
        {"page", "Page number"},
        {"sort", "created/updated/pushed/full_name"},
        {"direction", "asc or desc"},
        {"visibility", "all/public/private"},
        {"affiliation", "owner,collaborator,organization_member"}},
       false},
      {"github.repo.list_for_user",
       "List a user's repositories",
       "List public repositories for a user.",
       "GET",
       "/users/{username}/repos",
       {"username"},
       {{"per_page", "Results per page"}, {"page", "Page number"}, {"type", "owner/member/all"}},
       false},
      {"github.repo.create",
       "Create repository",
       "Create a repository for the authenticated user.",
       "POST",
       "/user/repos",
       {},
       {},
       true},
      {"github.repo.update",
       "Update repository",
       "Update repository settings.",
       "PATCH",
       "/repos/{owner}/{repo}",
       {"owner", "repo"},
       {},
       true},
      {"github.repo.branches",
       "List branches",
       "List branches of a repository.",
       "GET",
       "/repos/{owner}/{repo}/branches",
       {"owner", "repo"},
       {{"per_page", "Results per page"}, {"page", "Page number"}, {"protected", "Only protected"}},
       false},
      {"github.repo.branch",
       "Get branch",
       "Get a single branch.",
       "GET",
       "/repos/{owner}/{repo}/branches/{branch}",
       {"owner", "repo", "branch"},
       {},
       false},
      {"github.repo.commits",
       "List commits",
       "List commits on a repository.",
       "GET",
       "/repos/{owner}/{repo}/commits",
       {"owner", "repo"},
       {{"sha", "SHA or branch to start from"},
        {"path", "Only commits touching this path"},
        {"per_page", "Results per page"},
        {"page", "Page number"}},
       false},
      {"github.repo.contents",
       "Get repository contents",
       "Get file or directory contents. Use an empty path for the repository root.",
       "GET",
       "/repos/{owner}/{repo}/contents/{path}",
       {"owner", "repo", "path"},
       {{"ref", "Git ref"}},
       false},
      {"github.repo.contents.put",
       "Create or update file",
       "Create or update a file via the contents API.",
       "PUT",
       "/repos/{owner}/{repo}/contents/{path}",
       {"owner", "repo", "path"},
       {},
       true},
      {"github.repo.collaborators",
       "List collaborators",
       "List repository collaborators.",
       "GET",
       "/repos/{owner}/{repo}/collaborators",
       {"owner", "repo"},
       {{"per_page", "Results per page"}},
       false},

      // -- Issues -------------------------------------------------------------
      {"github.issue.list",
       "List issues",
       "List issues in a repository.",
       "GET",
       "/repos/{owner}/{repo}/issues",
       {"owner", "repo"},
       {{"state", "open/closed/all"},
        {"labels", "Comma-separated label names"},
        {"assignee", "Assignee login"},
        {"sort", "created/updated/comments"},
        {"direction", "asc or desc"},
        {"per_page", "Results per page"},
        {"page", "Page number"}},
       false},
      {"github.issue.get",
       "Get issue",
       "Fetch a single issue.",
       "GET",
       "/repos/{owner}/{repo}/issues/{issue_number}",
       {"owner", "repo", "issue_number"},
       {},
       false},
      {"github.issue.create",
       "Create issue",
       "Create an issue.",
       "POST",
       "/repos/{owner}/{repo}/issues",
       {"owner", "repo"},
       {},
       true},
      {"github.issue.update",
       "Update issue",
       "Update an issue (title, body, state, labels).",
       "PATCH",
       "/repos/{owner}/{repo}/issues/{issue_number}",
       {"owner", "repo", "issue_number"},
       {},
       true},
      {"github.issue.comment",
       "Comment on issue",
       "Add a comment to an issue.",
       "POST",
       "/repos/{owner}/{repo}/issues/{issue_number}/comments",
       {"owner", "repo", "issue_number"},
       {},
       true},
      {"github.issue.comments",
       "List issue comments",
       "List comments on an issue.",
       "GET",
       "/repos/{owner}/{repo}/issues/{issue_number}/comments",
       {"owner", "repo", "issue_number"},
       {{"per_page", "Results per page"}},
       false},

      // -- Pull requests ------------------------------------------------------
      {"github.pull.list",
       "List pull requests",
       "List pull requests in a repository.",
       "GET",
       "/repos/{owner}/{repo}/pulls",
       {"owner", "repo"},
       {{"state", "open/closed/all"},
        {"head", "Filter by head (user:ref)"},
        {"base", "Filter by base branch"},
        {"sort", "created/updated/popularity/long-running"},
        {"direction", "asc or desc"},
        {"per_page", "Results per page"},
        {"page", "Page number"}},
       false},
      {"github.pull.get",
       "Get pull request",
       "Fetch a single pull request.",
       "GET",
       "/repos/{owner}/{repo}/pulls/{pull_number}",
       {"owner", "repo", "pull_number"},
       {},
       false},
      {"github.pull.create",
       "Create pull request",
       "Open a pull request.",
       "POST",
       "/repos/{owner}/{repo}/pulls",
       {"owner", "repo"},
       {},
       true},
      {"github.pull.update",
       "Update pull request",
       "Update a pull request.",
       "PATCH",
       "/repos/{owner}/{repo}/pulls/{pull_number}",
       {"owner", "repo", "pull_number"},
       {},
       true},
      {"github.pull.merge",
       "Merge pull request",
       "Merge a pull request.",
       "PUT",
       "/repos/{owner}/{repo}/pulls/{pull_number}/merge",
       {"owner", "repo", "pull_number"},
       {},
       true},
      {"github.pull.files",
       "List pull request files",
       "List files changed in a pull request.",
       "GET",
       "/repos/{owner}/{repo}/pulls/{pull_number}/files",
       {"owner", "repo", "pull_number"},
       {{"per_page", "Results per page"}},
       false},
      {"github.pull.reviews",
       "List pull request reviews",
       "List reviews on a pull request.",
       "GET",
       "/repos/{owner}/{repo}/pulls/{pull_number}/reviews",
       {"owner", "repo", "pull_number"},
       {},
       false},
      {"github.pull.review",
       "Create pull request review",
       "Submit a review on a pull request.",
       "POST",
       "/repos/{owner}/{repo}/pulls/{pull_number}/reviews",
       {"owner", "repo", "pull_number"},
       {},
       true},

      // -- Actions / workflows ------------------------------------------------
      {"github.workflow.list",
       "List workflows",
       "List Actions workflows in a repository.",
       "GET",
       "/repos/{owner}/{repo}/actions/workflows",
       {"owner", "repo"},
       {{"per_page", "Results per page"}},
       false},
      {"github.workflow.get",
       "Get workflow",
       "Get a single workflow.",
       "GET",
       "/repos/{owner}/{repo}/actions/workflows/{workflow_id}",
       {"owner", "repo", "workflow_id"},
       {},
       false},
      {"github.workflow.dispatch",
       "Dispatch workflow",
       "Trigger a workflow_dispatch run.",
       "POST",
       "/repos/{owner}/{repo}/actions/workflows/{workflow_id}/dispatches",
       {"owner", "repo", "workflow_id"},
       {},
       true},
      {"github.workflow.runs",
       "List workflow runs",
       "List runs of a specific workflow.",
       "GET",
       "/repos/{owner}/{repo}/actions/workflows/{workflow_id}/runs",
       {"owner", "repo", "workflow_id"},
       {{"branch", "Filter by branch"},
        {"event", "Filter by event"},
        {"status", "queued/in_progress/completed"},
        {"per_page", "Results per page"},
        {"page", "Page number"}},
       false},
      {"github.run.list",
       "List workflow runs",
       "List all Actions runs in a repository.",
       "GET",
       "/repos/{owner}/{repo}/actions/runs",
       {"owner", "repo"},
       {{"branch", "Filter by branch"},
        {"event", "Filter by event"},
        {"status", "queued/in_progress/completed"},
        {"per_page", "Results per page"},
        {"page", "Page number"}},
       false},
      {"github.run.get",
       "Get workflow run",
       "Get a single workflow run.",
       "GET",
       "/repos/{owner}/{repo}/actions/runs/{run_id}",
       {"owner", "repo", "run_id"},
       {},
       false},
      {"github.run.jobs",
       "List run jobs",
       "List jobs for a workflow run.",
       "GET",
       "/repos/{owner}/{repo}/actions/runs/{run_id}/jobs",
       {"owner", "repo", "run_id"},
       {{"per_page", "Results per page"}},
       false},
      {"github.run.logs",
       "Download run logs",
       "Get the download URL for a run's logs (follow with a fetch).",
       "GET",
       "/repos/{owner}/{repo}/actions/runs/{run_id}/logs",
       {"owner", "repo", "run_id"},
       {},
       false},
      {"github.run.rerun",
       "Re-run workflow",
       "Re-run all jobs of a workflow run.",
       "POST",
       "/repos/{owner}/{repo}/actions/runs/{run_id}/rerun",
       {"owner", "repo", "run_id"},
       {},
       false},
      {"github.run.rerun_failed",
       "Re-run failed jobs",
       "Re-run only the failed jobs of a workflow run.",
       "POST",
       "/repos/{owner}/{repo}/actions/runs/{run_id}/rerun-failed-jobs",
       {"owner", "repo", "run_id"},
       {},
       false},
      {"github.run.cancel",
       "Cancel workflow run",
       "Cancel a workflow run.",
       "POST",
       "/repos/{owner}/{repo}/actions/runs/{run_id}/cancel",
       {"owner", "repo", "run_id"},
       {},
       false},
      {"github.run.artifacts",
       "List run artifacts",
       "List artifacts for a workflow run.",
       "GET",
       "/repos/{owner}/{repo}/actions/runs/{run_id}/artifacts",
       {"owner", "repo", "run_id"},
       {},
       false},

      // -- Releases -----------------------------------------------------------
      {"github.release.list",
       "List releases",
       "List releases for a repository.",
       "GET",
       "/repos/{owner}/{repo}/releases",
       {"owner", "repo"},
       {{"per_page", "Results per page"}, {"page", "Page number"}},
       false},
      {"github.release.create",
       "Create release",
       "Create a release.",
       "POST",
       "/repos/{owner}/{repo}/releases",
       {"owner", "repo"},
       {},
       true},

      // -- Users & search -----------------------------------------------------
      {"github.user.get",
       "Get authenticated user",
       "Fetch the authenticated user.",
       "GET",
       "/user",
       {},
       {},
       false},
      {"github.user.get_by_name",
       "Get user",
       "Fetch a user by login.",
       "GET",
       "/users/{username}",
       {"username"},
       {},
       false},
      {"github.search.repos",
       "Search repositories",
       "Search repositories.",
       "GET",
       "/search/repositories",
       {},
       {{"q", "Search query"}, {"per_page", "Results per page"}},
       false},
      {"github.search.code",
       "Search code",
       "Search code across GitHub.",
       "GET",
       "/search/code",
       {},
       {{"q", "Search query"}, {"per_page", "Results per page"}},
       false},
      {"github.search.issues",
       "Search issues and PRs",
       "Search issues and pull requests.",
       "GET",
       "/search/issues",
       {},
       {{"q", "Search query"}, {"per_page", "Results per page"}},
       false},
  };
  return kEndpoints;
}

}  // namespace

core::Status register_github_tools(plugin::ToolRegistry& registry, const core::Config& config,
                                   agent::HttpClient& http) {
  GitHubConfig github = GitHubConfig::from_config(config);
  if (!github.enabled) {
    return {};
  }

  auto integration = std::make_shared<Integration>(std::move(github), http);

  // Load a cached token when one is not already configured.
  if (!integration->auth.authenticated()) {
    if (auto loaded = integration->auth.load_cached(); loaded) {
      core::Log::logger()->info("github: loaded cached access token");
    }
  }
  if (integration->config.client_id.empty() && !integration->auth.authenticated()) {
    core::Log::logger()->warn(
        "github: enabled but no client_id configured; run `github.auth.begin` will fail until set");
  }

  std::vector<Status> statuses;

  auto add = [&](ToolDescriptor descriptor, plugin::ToolFn fn) {
    statuses.push_back(registry.add(plugin::make_tool(std::move(descriptor), std::move(fn))));
  };

  // -- Auth tools ----------------------------------------------------------
  add(make_descriptor("github.auth.status", "GitHub auth status",
                      "Report whether a GitHub access token is available and how the "
                      "integration is configured.",
                      {{"type", "object"}, {"properties", json::object()}}),
      [integration](const json& input, ToolContext&) { return auth_status(*integration, input); });

  add(make_descriptor("github.auth.begin", "Begin GitHub device flow",
                      "Start the GitHub device authorization flow. Returns a user code and a "
                      "verification URL for the user to visit.",
                      {{"type", "object"}, {"properties", json::object()}}),
      [integration](const json& input, ToolContext& ctx) {
        return auth_begin(*integration, input, ctx.cancellation);
      });

  add(make_descriptor(
          "github.auth.complete", "Complete GitHub device flow",
          "Poll until the user finishes authorizing the device, then cache the "
          "access token.",
          {{"type", "object"},
           {"properties",
            {{"timeout_seconds",
              {{"type", "integer"}, {"description", "How long to wait for authorization."}}}}}}),
      [integration](const json& input, ToolContext& ctx) {
        return auth_complete(*integration, input, ctx.cancellation);
      });

  add(make_descriptor("github.auth.logout", "GitHub logout",
                      "Forget the cached GitHub access token.", {{"type", "object"}}),
      [integration](const json& input, ToolContext&) { return auth_logout(*integration, input); });

  // -- Generic request -----------------------------------------------------
  add(make_descriptor(
          "github.request", "GitHub API request",
          "Perform an arbitrary authenticated GitHub REST API request. `path` is relative to the "
          "API base URL, e.g. \"/repos/octocat/hello-world\".",
          {{"type", "object"},
           {"properties",
            {{"method",
              {{"type", "string"},
               {"description", "HTTP method: GET, POST, PATCH, PUT or DELETE."}}},
             {"path", {{"type", "string"}, {"description", "API path, e.g. /repos/o/r."}}},
             {"query", {{"type", "object"}, {"description", "Query string parameters."}}},
             {"body", {{"type", "object"}, {"description", "JSON request body."}}}}},
           {"required", json::array({"method", "path"})}}),
      [integration](const json& input, ToolContext& ctx) {
        return generic_request(*integration, input, ctx.cancellation);
      });

  // -- Endpoint tools ------------------------------------------------------
  for (const auto& spec : endpoint_table()) {
    add(make_descriptor(spec.id, spec.name, spec.description, endpoint_schema(spec)),
        [integration, spec](const json& input, ToolContext& ctx) {
          return invoke_endpoint(*integration, spec, input, ctx.cancellation);
        });
  }

  // -- Docs search ---------------------------------------------------------
  add(make_descriptor("github.docs.search", "Search GitHub API docs",
                      "Search the bundled GitHub REST API reference for a query string.",
                      {{"type", "object"},
                       {"properties",
                        {{"query", {{"type", "string"}, {"description", "Search terms."}}},
                         {"max_results", {{"type", "integer"}}}}},
                       {"required", json::array({"query"})}}),
      [integration](const json& input, ToolContext&) { return docs_search(*integration, input); });

  for (const auto& status : statuses) {
    if (!status) {
      return status;
    }
  }
  core::Log::logger()->info("github: registered {} tools", statuses.size());
  return {};
}

}  // namespace freecoder::github
