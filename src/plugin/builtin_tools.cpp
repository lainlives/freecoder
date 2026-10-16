#include "freecoder/plugin/builtin_tools.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <regex>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#if !defined(_WIN32)
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#endif

#include "freecoder/core/diff.hpp"
#include "freecoder/plugin/registry.hpp"
#include "freecoder/plugin/tool.hpp"

namespace freecoder::plugin {
namespace {

namespace fs = std::filesystem;
using nlohmann::json;

[[nodiscard]] core::Result<std::string> require_string(const json& input, std::string_view field) {
  if (!input.is_object() || !input.contains(field) || !input.at(field).is_string()) {
    return core::fail(core::ErrorCode::InvalidArgument,
                      "expected a string field '" + std::string(field) + "'");
  }
  return input.at(field).get<std::string>();
}

[[nodiscard]] core::Result<std::string> read_file(const std::string& path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    return core::fail(core::ErrorCode::NotFound, "cannot read " + path);
  }
  std::ostringstream buffer;
  buffer << input.rdbuf();
  return buffer.str();
}

[[nodiscard]] core::Status write_file(const std::string& path, const std::string& content) {
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  if (!output) {
    return core::fail(core::ErrorCode::Unavailable, "cannot write " + path);
  }
  output << content;
  if (!output) {
    return core::fail(core::ErrorCode::Internal, "failed writing " + path);
  }
  return {};
}

[[nodiscard]] json diff_output(const std::string& path, std::string_view before,
                               std::string_view after) {
  const std::string diff = core::unified_diff(before, after, path);
  const auto stats = core::diff_stats(core::diff_lines(before, after));
  return json{{"path", path}, {"added", stats.added}, {"removed", stats.removed}, {"diff", diff}};
}

core::Result<ToolResult> read_tool(const json& input, ToolContext&) {
  auto path = require_string(input, "path");
  if (!path) {
    return std::unexpected(path.error());
  }
  auto content = read_file(*path);
  if (!content) {
    return std::unexpected(content.error());
  }
  return ToolResult{.output = json{{"path", *path}, {"content", *content}}};
}

core::Result<ToolResult> write_tool(const json& input, ToolContext&) {
  auto path = require_string(input, "path");
  if (!path) {
    return std::unexpected(path.error());
  }
  auto content = require_string(input, "content");
  if (!content) {
    return std::unexpected(content.error());
  }

  std::string before;
  std::error_code ec;
  if (fs::exists(*path, ec)) {
    if (auto previous = read_file(*path); previous) {
      before = *previous;
    }
  }
  if (auto status = write_file(*path, *content); !status) {
    return std::unexpected(status.error());
  }
  return ToolResult{.output = diff_output(*path, before, *content)};
}

core::Result<ToolResult> edit_tool(const json& input, ToolContext&) {
  auto path = require_string(input, "path");
  auto old_text = require_string(input, "old_string");
  auto new_text = require_string(input, "new_string");
  if (!path) {
    return std::unexpected(path.error());
  }
  if (!old_text) {
    return std::unexpected(old_text.error());
  }
  if (!new_text) {
    return std::unexpected(new_text.error());
  }
  if (old_text->empty()) {
    return core::fail(core::ErrorCode::InvalidArgument, "'old_string' must not be empty");
  }

  auto before = read_file(*path);
  if (!before) {
    return std::unexpected(before.error());
  }

  std::string after = *before;
  std::size_t replacements = 0;
  for (std::size_t pos = after.find(*old_text); pos != std::string::npos;
       pos = after.find(*old_text, pos + new_text->size())) {
    after.replace(pos, old_text->size(), *new_text);
    ++replacements;
  }
  if (replacements == 0) {
    return core::fail(core::ErrorCode::NotFound, "'old_string' not found in " + *path);
  }
  if (auto status = write_file(*path, after); !status) {
    return std::unexpected(status.error());
  }

  json output = diff_output(*path, *before, after);
  output["replacements"] = replacements;
  return ToolResult{.output = std::move(output)};
}

core::Result<ToolResult> list_tool(const json& input, ToolContext&) {
  auto path = require_string(input, "path");
  if (!path) {
    return std::unexpected(path.error());
  }
  std::error_code ec;
  if (!fs::is_directory(*path, ec)) {
    return core::fail(core::ErrorCode::NotFound, "not a directory: " + *path);
  }
  json entries = json::array();
  for (const auto& entry : fs::directory_iterator(*path, ec)) {
    entries.push_back({{"name", entry.path().filename().string()},
                       {"type", entry.is_directory(ec) ? "directory" : "file"}});
  }
  return ToolResult{.output = json{{"path", *path}, {"entries", std::move(entries)}}};
}

[[nodiscard]] ToolDescriptor descriptor(std::string id, std::string name, std::string description,
                                        json properties, json required,
                                        std::vector<std::string> capabilities = {"fs"}) {
  ToolDescriptor desc;
  desc.id = std::move(id);
  desc.name = std::move(name);
  desc.description = std::move(description);
  desc.input_schema = {
      {"type", "object"}, {"properties", std::move(properties)}, {"required", std::move(required)}};
  desc.capabilities = std::move(capabilities);
  return desc;
}

// --- Glob matching -----------------------------------------------------------

/// Match `text` against a glob `pattern`. `*` matches within a path segment, `?`
/// matches a single non-separator character, and `**` matches across segments.
[[nodiscard]] bool glob_match(std::string_view pattern, std::string_view text) {
  std::size_t pi = 0;
  std::size_t ti = 0;
  while (pi < pattern.size()) {
    const char pc = pattern[pi];
    if (pc == '*') {
      if (pi + 1 < pattern.size() && pattern[pi + 1] == '*') {
        std::size_t after = pi + 2;
        if (after < pattern.size() && pattern[after] == '/') {
          ++after;
        }
        for (std::size_t k = ti; k <= text.size(); ++k) {
          if (glob_match(pattern.substr(after), text.substr(k))) {
            return true;
          }
        }
        return false;
      }
      const std::size_t after = pi + 1;
      for (std::size_t k = ti; k <= text.size(); ++k) {
        if (glob_match(pattern.substr(after), text.substr(k))) {
          return true;
        }
        if (k < text.size() && text[k] == '/') {
          break;
        }
      }
      return false;
    }
    if (ti >= text.size()) {
      return false;
    }
    if (pc == '?') {
      if (text[ti] == '/') {
        return false;
      }
    } else if (pc != text[ti]) {
      return false;
    }
    ++pi;
    ++ti;
  }
  return ti == text.size();
}

// --- Shell execution ---------------------------------------------------------

constexpr std::size_t kMaxOutputBytes = std::size_t{64} * 1024;

struct CommandResult {
  int exit_code = -1;
  bool timed_out = false;
  bool truncated = false;
  std::string output;
};

#if !defined(_WIN32)

[[nodiscard]] core::Result<CommandResult> run_command(const std::string& command,
                                                      std::chrono::milliseconds timeout) {
  int pipefd[2];
  if (::pipe(pipefd) != 0) {
    return core::fail(core::ErrorCode::Unavailable, "pipe() failed");
  }
  const pid_t pid = ::fork();
  if (pid < 0) {
    ::close(pipefd[0]);
    ::close(pipefd[1]);
    return core::fail(core::ErrorCode::Unavailable, "fork() failed");
  }
  if (pid == 0) {
    ::setpgid(0, 0);
    ::close(pipefd[0]);
    ::dup2(pipefd[1], STDOUT_FILENO);
    ::dup2(pipefd[1], STDERR_FILENO);
    ::close(pipefd[1]);
    ::execl("/bin/sh", "sh", "-c", command.c_str(), static_cast<char*>(nullptr));
    ::_exit(127);
  }

  ::setpgid(pid, pid);  // best-effort; mirror the child's group for signalling.
  ::close(pipefd[1]);

  CommandResult result;
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  bool killed = false;
  bool eof = false;
  while (!eof) {
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) {
      killed = true;
      break;
    }
    const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
    const int slice = static_cast<int>(std::min<long long>(remaining.count(), 100));
    pollfd pfd{pipefd[0], POLLIN, 0};
    const int rc = ::poll(&pfd, 1, slice);
    if (rc < 0) {
      if (errno == EINTR) {
        continue;
      }
      break;
    }
    if (rc == 0) {
      continue;
    }
    if ((pfd.revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
      char chunk[4096];
      const ssize_t n = ::read(pipefd[0], chunk, sizeof(chunk));
      if (n > 0) {
        const std::size_t room =
            result.output.size() < kMaxOutputBytes ? kMaxOutputBytes - result.output.size() : 0;
        const std::size_t take = std::min(room, static_cast<std::size_t>(n));
        result.output.append(chunk, take);
        if (take < static_cast<std::size_t>(n)) {
          result.truncated = true;
        }
      } else if (n == 0) {
        eof = true;
      } else if (errno != EINTR) {
        break;
      }
    }
  }
  ::close(pipefd[0]);

  if (killed) {
    ::kill(-pid, SIGKILL);
    ::kill(pid, SIGKILL);
  }
  int status = 0;
  ::waitpid(pid, &status, 0);
  result.timed_out = killed;
  if (WIFEXITED(status) != 0) {
    result.exit_code = WEXITSTATUS(status);
  } else if (WIFSIGNALED(status) != 0) {
    result.exit_code = 128 + WTERMSIG(status);
  }
  return result;
}

#else  // _WIN32: best-effort, no timeout enforcement.

[[nodiscard]] core::Result<CommandResult> run_command(const std::string& command,
                                                      std::chrono::milliseconds) {
  FILE* pipe = _popen(command.c_str(), "r");
  if (pipe == nullptr) {
    return core::fail(core::ErrorCode::Unavailable, "_popen failed");
  }
  CommandResult result;
  char chunk[4096];
  while (std::fgets(chunk, sizeof(chunk), pipe) != nullptr) {
    if (result.output.size() < kMaxOutputBytes) {
      result.output += chunk;
    } else {
      result.truncated = true;
    }
  }
  result.exit_code = _pclose(pipe);
  return result;
}

#endif

core::Result<ToolResult> shell_run_tool(const json& input, ToolContext&) {
  auto command = require_string(input, "command");
  if (!command) {
    return std::unexpected(command.error());
  }
  long long timeout_ms = 120000;
  if (input.contains("timeout_ms") && input.at("timeout_ms").is_number_integer()) {
    timeout_ms = input.at("timeout_ms").get<long long>();
  }
  timeout_ms = std::clamp<long long>(timeout_ms, 1, 600000);

  auto result = run_command(*command, std::chrono::milliseconds(timeout_ms));
  if (!result) {
    return std::unexpected(result.error());
  }
  json output = {{"command", *command},
                 {"exit_code", result->exit_code},
                 {"timed_out", result->timed_out},
                 {"truncated", result->truncated},
                 {"output", result->output}};
  return ToolResult{.output = std::move(output), .truncated = result->truncated};
}

// --- Search ------------------------------------------------------------------

constexpr std::size_t kDefaultMaxResults = 200;
constexpr std::size_t kMaxFileBytes = std::size_t{2} * 1024 * 1024;

[[nodiscard]] std::size_t read_max_results(const json& input, std::size_t fallback) {
  if (input.contains("max_results") && input.at("max_results").is_number_unsigned()) {
    return std::clamp<std::size_t>(input.at("max_results").get<std::size_t>(), 1, 5000);
  }
  return fallback;
}

core::Result<ToolResult> glob_tool(const json& input, ToolContext&) {
  auto pattern = require_string(input, "pattern");
  if (!pattern) {
    return std::unexpected(pattern.error());
  }
  std::string base = ".";
  if (input.contains("path") && input.at("path").is_string()) {
    base = input.at("path").get<std::string>();
  }
  const std::size_t limit = read_max_results(input, kDefaultMaxResults);

  std::vector<std::string> matches;
  std::error_code ec;
  if (!fs::is_directory(base, ec)) {
    return core::fail(core::ErrorCode::NotFound, "not a directory: " + base);
  }
  const bool basename_only = pattern->find('/') == std::string::npos;
  for (const auto& entry :
       fs::recursive_directory_iterator(base, fs::directory_options::skip_permission_denied, ec)) {
    if (!entry.is_regular_file(ec)) {
      continue;
    }
    const std::string rel = fs::relative(entry.path(), base, ec).generic_string();
    const std::string name = entry.path().filename().string();
    if (glob_match(*pattern, rel) || (basename_only && glob_match(*pattern, name))) {
      matches.push_back(rel);
      if (matches.size() >= limit) {
        break;
      }
    }
  }
  std::sort(matches.begin(), matches.end());
  const std::size_t count = matches.size();
  const bool truncated = count >= limit;
  json out = {{"pattern", *pattern},
              {"path", base},
              {"matches", std::move(matches)},
              {"count", count},
              {"truncated", truncated}};
  return ToolResult{.output = std::move(out), .truncated = truncated};
}

core::Result<ToolResult> grep_tool(const json& input, ToolContext&) {
  auto pattern = require_string(input, "pattern");
  if (!pattern) {
    return std::unexpected(pattern.error());
  }
  std::string base = ".";
  if (input.contains("path") && input.at("path").is_string()) {
    base = input.at("path").get<std::string>();
  }
  std::string file_glob;
  if (input.contains("glob") && input.at("glob").is_string()) {
    file_glob = input.at("glob").get<std::string>();
  }
  const bool ignore_case = input.value("ignore_case", false);
  const std::size_t limit = read_max_results(input, kDefaultMaxResults);

  std::regex expression;
  try {
    expression = std::regex(
        *pattern, ignore_case ? (std::regex_constants::ECMAScript | std::regex_constants::icase)
                              : std::regex_constants::ECMAScript);
  } catch (const std::regex_error& e) {
    return core::fail(core::ErrorCode::InvalidArgument,
                      std::string("invalid pattern: ") + e.what());
  }

  std::error_code ec;
  if (!fs::is_directory(base, ec)) {
    return core::fail(core::ErrorCode::NotFound, "not a directory: " + base);
  }
  json matches = json::array();
  for (const auto& entry :
       fs::recursive_directory_iterator(base, fs::directory_options::skip_permission_denied, ec)) {
    if (!entry.is_regular_file(ec)) {
      continue;
    }
    const std::string name = entry.path().filename().string();
    if (!file_glob.empty() && !glob_match(file_glob, name)) {
      continue;
    }
    if (entry.file_size(ec) > kMaxFileBytes) {
      continue;
    }
    std::ifstream file(entry.path(), std::ios::binary);
    if (!file) {
      continue;
    }
    std::string line;
    std::size_t line_number = 0;
    while (std::getline(file, line)) {
      ++line_number;
      if (line.find('\0') != std::string::npos) {
        break;  // binary content; stop scanning this file
      }
      if (!std::regex_search(line, expression)) {
        continue;
      }
      matches.push_back({{"path", fs::relative(entry.path(), base, ec).generic_string()},
                         {"line", line_number},
                         {"text", line}});
      if (matches.size() >= limit) {
        break;
      }
    }
    if (matches.size() >= limit) {
      break;
    }
  }
  const std::size_t count = matches.size();
  const bool truncated = count >= limit;
  json out = {{"pattern", *pattern},
              {"path", base},
              {"matches", std::move(matches)},
              {"count", count},
              {"truncated", truncated}};
  return ToolResult{.output = std::move(out), .truncated = truncated};
}

}  // namespace

core::Status register_file_tools(ToolRegistry& registry) {
  FREECODER_TRY(registry.add(
      make_tool(descriptor("file.read", "Read file", "Read a text file and return its contents.",
                           {{"path", {{"type", "string"}}}}, json::array({"path"})),
                read_tool)));
  FREECODER_TRY(registry.add(
      make_tool(descriptor("file.write", "Write file",
                           "Write text to a file, replacing its contents; returns a unified diff.",
                           {{"path", {{"type", "string"}}}, {"content", {{"type", "string"}}}},
                           json::array({"path", "content"})),
                write_tool)));
  FREECODER_TRY(registry.add(make_tool(
      descriptor("file.edit", "Edit file",
                 "Replace an exact string in a file; returns a unified diff of the change.",
                 {{"path", {{"type", "string"}}},
                  {"old_string", {{"type", "string"}}},
                  {"new_string", {{"type", "string"}}}},
                 json::array({"path", "old_string", "new_string"})),
      edit_tool)));
  FREECODER_TRY(registry.add(
      make_tool(descriptor("file.list", "List directory", "List the entries of a directory.",
                           {{"path", {{"type", "string"}}}}, json::array({"path"})),
                list_tool)));
  return {};
}

core::Status register_shell_tools(ToolRegistry& registry) {
  FREECODER_TRY(registry.add(make_tool(
      descriptor("shell.run", "Run shell command",
                 "Run a command via /bin/sh and capture its combined output.",
                 {{"command", {{"type", "string"}}}, {"timeout_ms", {{"type", "integer"}}}},
                 json::array({"command"}), {"shell"}),
      shell_run_tool)));
  return {};
}

core::Status register_search_tools(ToolRegistry& registry) {
  FREECODER_TRY(registry.add(
      make_tool(descriptor("file.glob", "Glob files",
                           "Find files by glob pattern (** matches across directories).",
                           {{"pattern", {{"type", "string"}}},
                            {"path", {{"type", "string"}}},
                            {"max_results", {{"type", "integer"}}}},
                           json::array({"pattern"})),
                glob_tool)));
  FREECODER_TRY(
      registry.add(make_tool(descriptor("file.grep", "Search file contents",
                                        "Search files under a directory for a regular expression.",
                                        {{"pattern", {{"type", "string"}}},
                                         {"path", {{"type", "string"}}},
                                         {"glob", {{"type", "string"}}},
                                         {"ignore_case", {{"type", "boolean"}}},
                                         {"max_results", {{"type", "integer"}}}},
                                        json::array({"pattern"})),
                             grep_tool)));
  return {};
}

}  // namespace freecoder::plugin
