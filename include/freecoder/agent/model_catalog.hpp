#pragma once

#include <chrono>
#include <string>
#include <string_view>
#include <vector>

#include "freecoder/agent/registry.hpp"
#include "freecoder/agent/transport.hpp"
#include "freecoder/core/result.hpp"

namespace freecoder::agent {

/// OpenRouter's public model catalogue endpoint.
///
/// The endpoint needs no authentication, but when an API key is supplied it is
/// sent as a bearer token so future provider-filtered listings keep working.
inline constexpr std::string_view kOpenRouterModelsUrl = "https://openrouter.ai/api/v1/models";

/// Resolve the OpenRouter API key from the environment (`OPENROUTER_API_KEY`).
/// Returns an empty string when the variable is unset.
[[nodiscard]] std::string openrouter_api_key_from_env();

/// Parse an OpenRouter `GET /api/v1/models` response body into `ModelInfo`
/// records. Prices arrive as USD-per-token strings and are converted to
/// USD-per-million. Models that cannot emit text are skipped.
[[nodiscard]] core::Result<std::vector<ModelInfo>> parse_openrouter_models(std::string_view body);

/// Fetch the live OpenRouter catalogue over `http`.
///
/// This is intended for on-demand commands (e.g. `freecoder models --live`)
/// rather than engine start-up, so the default timeout is deliberately short.
[[nodiscard]] core::Result<std::vector<ModelInfo>> fetch_openrouter_models(
    HttpClient& http, std::string_view api_key = {},
    std::chrono::milliseconds timeout = std::chrono::milliseconds{8000});

}  // namespace freecoder::agent
