#pragma once

#include <chrono>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "freecoder/agent/provider.hpp"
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

/// Parse a `{ "data": [ {"id": ...} ] }` (OpenAI/Anthropic) or
/// `{ "models": [ {"id": ...} ] }` (freecoder server) body into ids.
[[nodiscard]] core::Result<std::vector<std::string>> parse_model_ids(std::string_view body);

/// Fetch the selectable model ids from the source selected by `spec.provider`:
///   * `openrouter` — the OpenRouter catalogue (`GET /api/v1/models`)
///   * `anthropic`  — the Anthropic Models API (`GET /v1/models`)
///   * otherwise    — the OpenAI-compatible `<base_url>/models`
///
/// `spec.base_url` may be empty to use the provider default, and
/// `spec.api_key` is attached as a bearer token (or `x-api-key` for Anthropic)
/// when non-empty.
[[nodiscard]] core::Result<std::vector<std::string>> fetch_provider_models(
    HttpClient& http, const ProviderSpec& spec,
    std::chrono::milliseconds timeout = std::chrono::milliseconds{5000});

/// A caching wrapper around the live OpenRouter catalogue.
///
/// `list()` returns the live models, refreshing at most once per TTL, and falls
/// back to `ModelRegistry::with_defaults()` when no transport is configured or a
/// refresh fails (a previously cached list is kept across transient failures).
/// Thread-safe; concurrent refreshes are serialised.
class ModelCatalogue {
 public:
  ModelCatalogue() = default;

  /// Configure the transport and cache policy. A null `http` keeps the
  /// catalogue on the built-in registry (offline mode).
  ModelCatalogue& configure(HttpClient* http,
                            std::chrono::milliseconds ttl = std::chrono::minutes(5),
                            std::chrono::milliseconds timeout = std::chrono::milliseconds{5000},
                            std::string api_key = {});

  /// The catalogue: cached live models when available, else the built-in list.
  [[nodiscard]] std::vector<ModelInfo> list();

  /// Drop the cached entries so the next `list()` refreshes.
  void invalidate();

 private:
  std::mutex mutex_;
  HttpClient* http_ = nullptr;
  std::chrono::milliseconds ttl_{std::chrono::minutes(5)};
  std::chrono::milliseconds timeout_{std::chrono::milliseconds{5000}};
  std::string api_key_;
  std::vector<ModelInfo> cached_;
  std::chrono::steady_clock::time_point refreshed_at_{};
  bool fresh_ = false;
};

}  // namespace freecoder::agent
