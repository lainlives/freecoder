#pragma once

#include "freecoder/core/result.hpp"

namespace freecoder::agent {
class HttpClient;
}  // namespace freecoder::agent

namespace freecoder::plugin {
class ToolRegistry;
}  // namespace freecoder::plugin

namespace freecoder::sdk {

/// Register the web tools into `registry`:
///   * `web.fetch` — GET a URL and return its text (HTML is stripped to text)
///
/// `http` must outlive the registered tool (typically a process-lifetime
/// client).
[[nodiscard]] core::Status register_web_tools(plugin::ToolRegistry& registry,
                                              agent::HttpClient& http);

}  // namespace freecoder::sdk
