#pragma once

#include <memory>
#include <string>

#include "freecoder/tui/app.hpp"

namespace freecoder::agent {
class ModelProvider;
}
namespace freecoder::sdk {
class Client;
}
namespace freecoder::server {
class Client;
}  // namespace freecoder::server

namespace freecoder::tui {

/// A TUI backend driving the in-process SDK engine.
[[nodiscard]] std::unique_ptr<Backend> make_local_backend(sdk::Client& client,
                                                          agent::ModelProvider* provider,
                                                          std::string model);

/// A TUI backend driving a remote freecoder server.
[[nodiscard]] std::unique_ptr<Backend> make_remote_backend(server::Client& client);

}  // namespace freecoder::tui