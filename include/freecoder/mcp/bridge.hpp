#pragma once

#include <cstddef>
#include <string>

#include "freecoder/core/result.hpp"
#include "freecoder/mcp/client.hpp"
#include "freecoder/plugin/registry.hpp"

namespace freecoder::mcp {

/// Register every tool advertised by `client` into `registry`.
///
/// Tool ids are `prefix + "." + <mcp tool name>` (or just the name when
/// `prefix` is empty). The `client` must outlive the registry entries.
/// Returns the number of tools successfully registered.
[[nodiscard]] core::Result<std::size_t> register_tools(McpClient& client,
                                                       plugin::ToolRegistry& registry,
                                                       std::string prefix);

}  // namespace freecoder::mcp