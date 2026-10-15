#pragma once

#include <cstddef>
#include <memory>
#include <string>

#include "freecoder/tui/app.hpp"

namespace freecoder::agent {
class HttpClient;
class ModelProvider;
}  // namespace freecoder::agent
namespace freecoder::sdk {
class Client;
}
namespace freecoder::server {
class Client;
}  // namespace freecoder::server

namespace freecoder::tui {

/// A TUI backend driving the in-process SDK engine.
///
/// The backend owns the model provider and rebuilds it whenever a setting
/// changes, so the options menu takes effect immediately. `http` may be null
/// when the build has no HTTP transport.
[[nodiscard]] std::unique_ptr<Backend> make_local_backend(sdk::Client& client,
                                                          agent::HttpClient* http,
                                                          std::size_t max_fallbacks = 2);

/// A TUI backend driving a remote freecoder server.
[[nodiscard]] std::unique_ptr<Backend> make_remote_backend(server::Client& client);

}  // namespace freecoder::tui