#include "freecoder/plugin/builtin_tools.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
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

#include "../detail/json_util.hpp"
#include "freecoder/agent/message.hpp"
#include "freecoder/agent/session.hpp"
#include "freecoder/core/diff.hpp"
#include "freecoder/plugin/registry.hpp"
#include "freecoder/plugin/tool.hpp"

namespace freecoder::plugin {
namespace {

namespace fs = std::filesystem;
using nlohmann::json;

using freecoder::detail::require_string;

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

// --- Patch application -------------------------------------------------------

struct PatchHunk {
  std::size_t old_start = 0;
  std::vector<core::DiffLine> lines;
};

struct FilePatch {
  std::string path;
  std::vector<PatchHunk> hunks;
};

/// Strip a unified-diff path (`b/src/x.cpp`, `a/x`, or `/dev/null`).
[[nodiscard]] std::string patch_path(std::string_view raw) {
  std::string text(raw);
  if (const auto tab = text.find('\t'); tab != std::string::npos) {
    text.resize(tab);
  }
  while (!text.empty() && (text.back() == ' ' || text.back() == '\r')) {
    text.pop_back();
  }
  if (text == "/dev/null") {
    return {};
  }
  if (text.starts_with("a/") || text.starts_with("b/")) {
    text = text.substr(2);
  }
  if (text.starts_with('/')) {
    text = text.substr(1);
  }
  return text;
}

[[nodiscard]] core::Result<std::vector<FilePatch>> parse_patch(std::string_view text) {
  std::vector<FilePatch> files;
  std::size_t start = 0;
  while (start <= text.size()) {
    const auto pos = text.find('\n', start);
    const auto end = pos == std::string_view::npos ? text.size() : pos;
    const std::string_view line = text.substr(start, end - start);
    if (line.starts_with("+++ ")) {
      files.push_back(FilePatch{.path = patch_path(line.substr(4)), .hunks = {}});
    } else if (line.starts_with("@@")) {
      if (files.empty()) {
        return core::fail(core::ErrorCode::InvalidArgument, "hunk before any file header");
      }
      const auto minus = line.find("-");
      const auto plus = line.find("+");
      if (minus == std::string_view::npos || plus == std::string_view::npos) {
        return core::fail(core::ErrorCode::InvalidArgument, "malformed hunk header");
      }
      std::size_t number_end = minus + 1;
      while (number_end < line.size() &&
             std::isdigit(static_cast<unsigned char>(line[number_end]))) {
        ++number_end;
      }
      const auto digits = line.substr(minus + 1, number_end - minus - 1);
      PatchHunk hunk;
      hunk.old_start =
          digits.empty() ? 0 : static_cast<std::size_t>(std::stoul(std::string(digits)));
      files.back().hunks.push_back(std::move(hunk));
    } else if (!files.empty() && !files.back().hunks.empty() && !line.empty()) {
      const char marker = line.front();
      if (marker == ' ' || marker == '+' || marker == '-') {
        auto& hunk = files.back().hunks.back();
        const core::DiffKind kind = marker == '+'   ? core::DiffKind::Added
                                    : marker == '-' ? core::DiffKind::Removed
                                                    : core::DiffKind::Context;
        hunk.lines.push_back({kind, std::string(line.substr(1))});
      }
    }
    if (pos == std::string_view::npos) {
      break;
    }
    start = pos + 1;
  }
  if (files.empty()) {
    return core::fail(core::ErrorCode::InvalidArgument, "no file headers found in patch");
  }
  return files;
}

struct SplitContent {
  std::vector<std::string> lines;
  bool trailing_newline = false;
};

[[nodiscard]] SplitContent split_content(std::string_view text) {
  SplitContent out;
  if (text.empty()) {
    return out;
  }
  out.trailing_newline = text.back() == '\n';
  std::size_t start = 0;
  while (start < text.size()) {
    const auto pos = text.find('\n', start);
    if (pos == std::string_view::npos) {
      out.lines.emplace_back(text.substr(start));
      break;
    }
    out.lines.emplace_back(text.substr(start, pos - start));
    start = pos + 1;
  }
  return out;
}

[[nodiscard]] std::string join_content(const std::vector<std::string>& lines,
                                       bool trailing_newline) {
  std::string out;
  for (std::size_t i = 0; i < lines.size(); ++i) {
    out += lines[i];
    if (i + 1 < lines.size() || trailing_newline) {
      out += '\n';
    }
  }
  return out;
}

/// Apply all hunks to `lines`, returning the resulting line list.
[[nodiscard]] core::Result<std::vector<std::string>> apply_hunks(
    const std::vector<std::string>& lines, const std::vector<PatchHunk>& hunks) {
  std::vector<std::string> out;
  std::size_t cursor = 0;
  for (const auto& hunk : hunks) {
    std::size_t pos = hunk.old_start > 0 ? hunk.old_start - 1 : 0;
    if (pos < cursor) {
      pos = cursor;
    }
    if (pos > lines.size()) {
      return core::fail(core::ErrorCode::FailedPrecondition, "hunk offset past end of file");
    }
    while (cursor < pos) {
      out.push_back(lines[cursor++]);
    }
    for (const auto& line : hunk.lines) {
      switch (line.kind) {
        case core::DiffKind::Context:
          if (cursor >= lines.size() || lines[cursor] != line.text) {
            return core::fail(core::ErrorCode::FailedPrecondition, "patch context does not match");
          }
          out.push_back(lines[cursor++]);
          break;
        case core::DiffKind::Removed:
          if (cursor >= lines.size() || lines[cursor] != line.text) {
            return core::fail(core::ErrorCode::FailedPrecondition, "patch removal does not match");
          }
          ++cursor;
          break;
        case core::DiffKind::Added:
          out.push_back(line.text);
          break;
      }
    }
  }
  while (cursor < lines.size()) {
    out.push_back(lines[cursor++]);
  }
  return out;
}

core::Result<ToolResult> patch_tool(const json& input, ToolContext&) {
  auto patch = require_string(input, "patch");
  if (!patch) {
    return std::unexpected(patch.error());
  }
  std::string base = ".";
  if (input.contains("path") && input.at("path").is_string()) {
    base = input.at("path").get<std::string>();
  }

  auto files = parse_patch(*patch);
  if (!files) {
    return std::unexpected(files.error());
  }

  json applied = json::array();
  for (const auto& file : *files) {
    if (file.path.empty()) {
      return core::fail(core::ErrorCode::InvalidArgument, "patch targets /dev/null");
    }
    const fs::path target = fs::path(base) / file.path;
    auto before = read_file(target.string());
    if (!before) {
      return std::unexpected(before.error());
    }
    const SplitContent split = split_content(*before);
    auto after_lines = apply_hunks(split.lines, file.hunks);
    if (!after_lines) {
      return core::fail(after_lines.error().code(),
                        file.path + ": " + after_lines.error().message());
    }
    const std::string after = join_content(*after_lines, split.trailing_newline);
    if (auto status = write_file(target.string(), after); !status) {
      return std::unexpected(status.error());
    }

    const auto diff = core::diff_lines(*before, after);
    const auto stats = core::diff_stats(diff);
    applied.push_back({{"path", file.path},
                       {"hunks", file.hunks.size()},
                       {"added", stats.added},
                       {"removed", stats.removed}});
  }

  const std::size_t count = applied.size();
  json out = {{"files", std::move(applied)}, {"count", count}};
  return ToolResult{.output = std::move(out)};
}

// --- Todo list ---------------------------------------------------------------

struct TodoItem {
  std::string content;
  std::string status = "pending";
  std::string priority = "medium";
};

/// Session-scoped todo list shared by the `todo.write`/`todo.read` tools.
struct TodoStore {
  std::mutex mutex;
  std::vector<TodoItem> items;
};

[[nodiscard]] json todos_json(const std::vector<TodoItem>& items) {
  json array = json::array();
  for (const auto& item : items) {
    array.push_back(
        {{"content", item.content}, {"status", item.status}, {"priority", item.priority}});
  }
  return array;
}

[[nodiscard]] core::Result<std::vector<TodoItem>> parse_todos(const json& input) {
  if (!input.contains("todos") || !input.at("todos").is_array()) {
    return core::fail(core::ErrorCode::InvalidArgument, "'todos' must be an array");
  }
  std::vector<TodoItem> items;
  for (const auto& entry : input.at("todos")) {
    if (!entry.is_object() || !entry.contains("content") || !entry.at("content").is_string()) {
      return core::fail(core::ErrorCode::InvalidArgument, "each todo requires a string 'content'");
    }
    TodoItem item;
    item.content = entry.at("content").get<std::string>();
    if (entry.contains("status") && entry.at("status").is_string()) {
      item.status = entry.at("status").get<std::string>();
    }
    if (entry.contains("priority") && entry.at("priority").is_string()) {
      item.priority = entry.at("priority").get<std::string>();
    }
    items.push_back(std::move(item));
  }
  return items;
}

core::Result<ToolResult> todo_write(const json& input, ToolContext& ctx,
                                    const std::shared_ptr<TodoStore>& store) {
  auto items = parse_todos(input);
  if (!items) {
    return std::unexpected(items.error());
  }
  std::vector<TodoItem> snapshot;
  {
    std::lock_guard lock(store->mutex);
    store->items = std::move(*items);
    snapshot = store->items;
  }
  json todos = todos_json(snapshot);
  ctx.emit("todo.updated", json{{"todos", todos}, {"count", snapshot.size()}});
  json out = {{"todos", std::move(todos)}, {"count", snapshot.size()}};
  return ToolResult{.output = std::move(out)};
}

core::Result<ToolResult> todo_read(const json&, ToolContext&,
                                   const std::shared_ptr<TodoStore>& store) {
  std::vector<TodoItem> snapshot;
  {
    std::lock_guard lock(store->mutex);
    snapshot = store->items;
  }
  json out = {{"todos", todos_json(snapshot)}, {"count", snapshot.size()}};
  return ToolResult{.output = std::move(out)};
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
  FREECODER_TRY(registry.add(make_tool(
      descriptor("file.patch", "Apply patch", "Apply a unified diff to the file(s) it names.",
                 {{"patch", {{"type", "string"}}}, {"path", {{"type", "string"}}}},
                 json::array({"patch"})),
      patch_tool)));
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

core::Status register_todo_tools(ToolRegistry& registry) {
  auto store = std::make_shared<TodoStore>();
  json todo_item = {{"type", "object"},
                    {"properties",
                     {{"content", {{"type", "string"}}},
                      {"status", {{"type", "string"}}},
                      {"priority", {{"type", "string"}}}}},
                    {"required", json::array({"content"})}};
  FREECODER_TRY(registry.add(make_tool(
      descriptor("todo.write", "Write todos",
                 "Replace the session todo list with the provided items.",
                 {{"todos", {{"type", "array"}, {"items", todo_item}}}}, json::array({"todos"}),
                 {"state"}),
      [store](const json& input, ToolContext& ctx) { return todo_write(input, ctx, store); })));
  FREECODER_TRY(registry.add(make_tool(
      descriptor("todo.read", "Read todos", "Return the current session todo list.", json::object(),
                 json::array(), {"state"}),
      [store](const json& input, ToolContext& ctx) { return todo_read(input, ctx, store); })));
  return {};
}

namespace {

// --- Pinned context ----------------------------------------------------------

constexpr std::size_t kMaxPinnedMessages = 5;

using agent::Message;
using agent::Role;

/// Load the session's pinned-message array, validating the session context.
[[nodiscard]] core::Result<json> load_pinned(const ToolContext& ctx) {
  if (ctx.session == nullptr || ctx.session_id == nullptr) {
    return core::fail(core::ErrorCode::FailedPrecondition, "pin tools require a session context");
  }
  auto metadata = ctx.session->metadata(*ctx.session_id);
  if (!metadata) {
    return std::unexpected(metadata.error());
  }
  if (!metadata->is_object()) {
    return core::fail(core::ErrorCode::FailedPrecondition, "session metadata is not an object");
  }
  json pinned = metadata->value("pinned_messages", json::array());
  if (!pinned.is_array()) {
    return core::fail(core::ErrorCode::FailedPrecondition,
                      "session pinned_messages metadata is not an array");
  }
  return pinned;
}

/// Persist the pinned-message array into the session metadata.
[[nodiscard]] core::Status store_pinned(const ToolContext& ctx, const json& pinned) {
  auto metadata = ctx.session->metadata(*ctx.session_id);
  if (!metadata) {
    return std::unexpected(metadata.error());
  }
  (*metadata)["pinned_messages"] = pinned;
  return ctx.session->update_metadata(*ctx.session_id, std::move(*metadata));
}

/// True when a pinned entry carries the given non-empty message id.
[[nodiscard]] bool pinned_entry_matches(const json& entry, const std::string& id) {
  if (id.empty() || !entry.is_object()) {
    return false;
  }
  const auto found = entry.find("id");
  return found != entry.end() && found->is_string() && found->get<std::string>() == id;
}

[[nodiscard]] core::Result<ToolResult> pin_message_tool(const json& input, ToolContext& ctx) {
  auto pinned = load_pinned(ctx);
  if (!pinned) {
    return std::unexpected(pinned.error());
  }

  Message message;
  if (input.contains("message_id")) {
    auto id = require_string(input, "message_id");
    if (!id) {
      return std::unexpected(id.error());
    }
    auto messages = ctx.session->messages(*ctx.session_id);
    if (!messages) {
      return std::unexpected(messages.error());
    }
    const auto found = std::find_if(messages->begin(), messages->end(),
                                    [&](const Message& entry) { return entry.id == *id; });
    if (found == messages->end()) {
      return core::fail(core::ErrorCode::NotFound, "no message with id '" + *id + "'");
    }
    message = *found;
  } else if (input.contains("text")) {
    auto text = require_string(input, "text");
    if (!text) {
      return std::unexpected(text.error());
    }
    message = Message::text_message(Role::User, std::move(*text));
  } else {
    auto messages = ctx.session->messages(*ctx.session_id);
    if (!messages) {
      return std::unexpected(messages.error());
    }
    const auto found = std::find_if(messages->rbegin(), messages->rend(),
                                    [](const Message& entry) { return entry.role == Role::User; });
    if (found == messages->rend()) {
      return core::fail(core::ErrorCode::NotFound,
                        "no user message to pin; pass 'message_id' or 'text'");
    }
    message = *found;
  }

  if (message.id.empty()) {
    message.id = agent::make_id("msg");
  }

  // Re-pinning refreshes a message's position in the eviction order.
  pinned->erase(
      std::remove_if(pinned->begin(), pinned->end(),
                     [&](const json& entry) { return pinned_entry_matches(entry, message.id); }),
      pinned->end());
  pinned->push_back(message);
  if (pinned->size() > kMaxPinnedMessages) {
    const auto excess = static_cast<json::difference_type>(pinned->size() - kMaxPinnedMessages);
    pinned->erase(pinned->begin(), pinned->begin() + excess);
  }

  if (auto status = store_pinned(ctx, *pinned); !status) {
    return std::unexpected(status.error());
  }
  return ToolResult{.output = json{{"pinned", *pinned}, {"count", pinned->size()}}};
}

[[nodiscard]] core::Result<ToolResult> unpin_message_tool(const json& input, ToolContext& ctx) {
  auto pinned = load_pinned(ctx);
  if (!pinned) {
    return std::unexpected(pinned.error());
  }

  bool removed = false;
  if (input.contains("message_id")) {
    auto id = require_string(input, "message_id");
    if (!id) {
      return std::unexpected(id.error());
    }
    const auto before = pinned->size();
    pinned->erase(
        std::remove_if(pinned->begin(), pinned->end(),
                       [&](const json& entry) { return pinned_entry_matches(entry, *id); }),
        pinned->end());
    removed = pinned->size() != before;
  } else if (input.contains("index")) {
    if (!input.at("index").is_number_integer()) {
      return core::fail(core::ErrorCode::InvalidArgument, "expected an integer field 'index'");
    }
    const auto index = input.at("index").get<std::int64_t>();
    if (index < 0 || static_cast<std::size_t>(index) >= pinned->size()) {
      return core::fail(core::ErrorCode::NotFound, "pinned message index out of range");
    }
    pinned->erase(pinned->begin() + index);
    removed = true;
  } else {
    return core::fail(core::ErrorCode::InvalidArgument,
                      "pass 'message_id' or 'index' to select a pinned message");
  }

  if (!removed) {
    return core::fail(core::ErrorCode::NotFound, "no pinned message matched");
  }
  if (auto status = store_pinned(ctx, *pinned); !status) {
    return std::unexpected(status.error());
  }
  return ToolResult{.output = json{{"pinned", *pinned}, {"count", pinned->size()}}};
}

[[nodiscard]] core::Result<ToolResult> list_pinned_tool(const json&, ToolContext& ctx) {
  auto pinned = load_pinned(ctx);
  if (!pinned) {
    return std::unexpected(pinned.error());
  }
  return ToolResult{.output = json{{"pinned", *pinned}, {"count", pinned->size()}}};
}

[[nodiscard]] core::Result<ToolResult> clear_pinned_tool(const json&, ToolContext& ctx) {
  auto pinned = load_pinned(ctx);  // also validates the session context
  if (!pinned) {
    return std::unexpected(pinned.error());
  }
  if (auto status = store_pinned(ctx, json::array()); !status) {
    return std::unexpected(status.error());
  }
  return ToolResult{.output = json{{"status", "cleared"}, {"count", 0}}};
}

}  // namespace

core::Status register_pin_tools(ToolRegistry& registry) {
  FREECODER_TRY(registry.add(make_tool(
      descriptor("pin.message", "Pin message",
                 "Pin a message into the model context. Pass 'message_id' to pin a stored "
                 "message, 'text' to pin new text, or neither to pin the most recent user "
                 "message. At most five messages stay pinned; pinning a sixth evicts the "
                 "oldest.",
                 {{"message_id", {{"type", "string"}}}, {"text", {{"type", "string"}}}},
                 json::array(), {"state"}),
      pin_message_tool)));
  FREECODER_TRY(registry.add(
      make_tool(descriptor("unpin.message", "Unpin message",
                           "Remove one pinned message, selected by 'message_id' or by its 0-based "
                           "'index' in the pinned list.",
                           {{"message_id", {{"type", "string"}}}, {"index", {{"type", "integer"}}}},
                           json::array(), {"state"}),
                unpin_message_tool)));
  FREECODER_TRY(registry.add(
      make_tool(descriptor("list.pinned", "List pinned messages",
                           "List the messages currently pinned into the model context.",
                           json::object(), json::array(), {"state"}),
                list_pinned_tool)));
  FREECODER_TRY(
      registry.add(make_tool(descriptor("clear.pinned", "Clear pinned messages",
                                        "Remove every pinned message from the model context.",
                                        json::object(), json::array(), {"state"}),
                             clear_pinned_tool)));
  return {};
}

}  // namespace freecoder::plugin
