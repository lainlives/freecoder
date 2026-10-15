#pragma once

#include "freecoder/agent/model.hpp"
#include "freecoder/agent/model_catalog.hpp"
#include "freecoder/core/cancellation.hpp"
#include "freecoder/sdk/client.hpp"
#include "freecoder/server/http.hpp"

namespace freecoder::server {

/// State the REST routes operate on.
struct ApiContext {
  sdk::Client* client = nullptr;               ///< Required; tools, bus, sessions.
  agent::ModelProvider* provider = nullptr;    ///< Optional; for /v1/agent/run.
  agent::ModelCatalogue* catalogue = nullptr;  ///< Optional; supplies /v1/models.
  core::CancellationToken shutdown{};          ///< Cancelled when the server stops.
};

/// Build the REST router exposed by a freecoder server.
[[nodiscard]] Router make_router(ApiContext context);

}  // namespace freecoder::server