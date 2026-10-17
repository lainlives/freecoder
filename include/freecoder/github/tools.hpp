#pragma once

#include "freecoder/core/config.hpp"
#include "freecoder/core/result.hpp"

namespace freecoder::agent {
class HttpClient;
}  // namespace freecoder::agent

namespace freecoder::plugin {
class ToolRegistry;
}  // namespace freecoder::plugin

namespace freecoder::github {

/// Register the GitHub tool suite into `registry`.
///
/// The tools are only registered when `github.enabled` is true in `config`, so
/// the integration is entirely opt-in. `http` must outlive the registered tools
/// (typically a process-lifetime client).
///
/// Registers, among others:
///   * `github.auth.status` / `begin` / `complete` / `logout` — device-flow auth
///   * `github.request`            — arbitrary authenticated REST call
///   * `github.repo.*`             — repositories, branches, commits, contents
///   * `github.issue.*`            — issues and comments
///   * `github.pull.*`             — pull requests and reviews
///   * `github.workflow.*`         — Actions workflows and runs
///   * `github.release.*`          — releases
///   * `github.search.*`           — repository / code / issue search
///   * `github.docs.search`        — search the bundled REST API reference
[[nodiscard]] core::Status register_github_tools(plugin::ToolRegistry& registry,
                                                 const core::Config& config,
                                                 agent::HttpClient& http);

}  // namespace freecoder::github
