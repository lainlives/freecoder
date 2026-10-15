// First-party "filetools" plugin: filesystem tools authored with the C++ SDK.
//
// Registers:
//   fs.read    read a text file
//   fs.list    list directory entries
//   fs.write   write a text file
//   fs.exists  test whether a path exists
//
// Declares the `fs` capability so a host capability policy can gate it.

#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>

#include "freecoder/plugin/registry.hpp"
#include "freecoder/plugin/sdk.hpp"
#include "freecoder/plugin/tool.hpp"

namespace {

namespace fs = std::filesystem;

using freecoder::core::ErrorCode;
using freecoder::core::Result;
using freecoder::plugin::PluginBase;
using freecoder::plugin::PluginContext;
using freecoder::plugin::PluginMetadata;
using freecoder::plugin::ToolContext;
using freecoder::plugin::ToolDescriptor;
using freecoder::plugin::ToolResult;

/// Read a required string field from the tool input.
[[nodiscard]] Result<std::string> require_string(const nlohmann::json& input,
                                                 std::string_view field) {
  if (!input.is_object() || !input.contains(field) || !input.at(field).is_string()) {
    return freecoder::core::fail(ErrorCode::InvalidArgument,
                                 "expected a string field '" + std::string(field) + "'");
  }
  return input.at(field).get<std::string>();
}

Result<ToolResult> fs_read(const nlohmann::json& input, ToolContext&) {
  auto path = require_string(input, "path");
  if (!path) {
    return std::unexpected(path.error());
  }
  std::ifstream file(*path, std::ios::binary);
  if (!file) {
    return freecoder::core::fail(ErrorCode::NotFound, "cannot open file: " + *path);
  }
  std::ostringstream buffer;
  buffer << file.rdbuf();
  return ToolResult{.output = nlohmann::json{{"path", *path}, {"content", buffer.str()}}};
}

Result<ToolResult> fs_write(const nlohmann::json& input, ToolContext&) {
  auto path = require_string(input, "path");
  if (!path) {
    return std::unexpected(path.error());
  }
  auto content = require_string(input, "content");
  if (!content) {
    return std::unexpected(content.error());
  }
  std::ofstream file(*path, std::ios::binary | std::ios::trunc);
  if (!file) {
    return freecoder::core::fail(ErrorCode::Unavailable, "cannot write file: " + *path);
  }
  file << *content;
  if (!file) {
    return freecoder::core::fail(ErrorCode::Internal, "write failed: " + *path);
  }
  return ToolResult{.output = nlohmann::json{{"path", *path}, {"bytes", content->size()}}};
}

Result<ToolResult> fs_list(const nlohmann::json& input, ToolContext&) {
  auto path = require_string(input, "path");
  if (!path) {
    return std::unexpected(path.error());
  }
  std::error_code ec;
  if (!fs::is_directory(*path, ec)) {
    return freecoder::core::fail(ErrorCode::NotFound, "not a directory: " + *path);
  }
  nlohmann::json entries = nlohmann::json::array();
  for (const auto& entry : fs::directory_iterator(*path, ec)) {
    const bool is_dir = entry.is_directory(ec);
    entries.push_back(
        {{"name", entry.path().filename().string()}, {"type", is_dir ? "directory" : "file"}});
  }
  return ToolResult{.output = nlohmann::json{{"path", *path}, {"entries", entries}}};
}

Result<ToolResult> fs_exists(const nlohmann::json& input, ToolContext&) {
  auto path = require_string(input, "path");
  if (!path) {
    return std::unexpected(path.error());
  }
  std::error_code ec;
  const bool exists = fs::exists(*path, ec);
  return ToolResult{.output = nlohmann::json{{"path", *path}, {"exists", exists}}};
}

[[nodiscard]] ToolDescriptor make_descriptor(std::string id, std::string name,
                                             std::string description, nlohmann::json properties,
                                             nlohmann::json required) {
  ToolDescriptor descriptor;
  descriptor.id = std::move(id);
  descriptor.name = std::move(name);
  descriptor.description = std::move(description);
  descriptor.input_schema = {
      {"type", "object"},
      {"properties", std::move(properties)},
      {"required", std::move(required)},
  };
  descriptor.capabilities = {"fs"};
  return descriptor;
}

class FileToolsPlugin final : public PluginBase {
 public:
  [[nodiscard]] const PluginMetadata& metadata() const noexcept override {
    static const PluginMetadata meta{
        .id = "dev.freecoder.filetools",
        .name = "File Tools",
        .version = "0.1.0",
        .author = "freecoder",
        .description = "Filesystem tools: read, write, list and existence checks.",
        .dependencies = {},
    };
    return meta;
  }

  [[nodiscard]] freecoder::core::Status setup(PluginContext& ctx) override {
    using freecoder::plugin::make_tool;

    FREECODER_TRY(ctx.tools->add(make_tool(
        make_descriptor("fs.read", "Read file", "Read a text file and return its contents.",
                        {{"path", {{"type", "string"}}}}, nlohmann::json::array({"path"})),
        fs_read)));
    FREECODER_TRY(ctx.tools->add(make_tool(
        make_descriptor("fs.write", "Write file", "Write text to a file, replacing its contents.",
                        {{"path", {{"type", "string"}}}, {"content", {{"type", "string"}}}},
                        nlohmann::json::array({"path", "content"})),
        fs_write)));
    FREECODER_TRY(ctx.tools->add(make_tool(
        make_descriptor("fs.list", "List directory", "List the entries of a directory.",
                        {{"path", {{"type", "string"}}}}, nlohmann::json::array({"path"})),
        fs_list)));
    FREECODER_TRY(ctx.tools->add(make_tool(
        make_descriptor("fs.exists", "Path exists", "Report whether a path exists.",
                        {{"path", {{"type", "string"}}}}, nlohmann::json::array({"path"})),
        fs_exists)));
    return {};
  }
};

}  // namespace

FREECODER_DEFINE_PLUGIN(FileToolsPlugin, freecoder_filetools)
