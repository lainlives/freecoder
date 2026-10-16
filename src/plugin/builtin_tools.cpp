#include "freecoder/plugin/builtin_tools.hpp"

#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>
#include <string_view>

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

}  // namespace freecoder::plugin
