#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "freecoder/agent/model.hpp"
#include "freecoder/agent/registry.hpp"
#include "freecoder/agent/transport.hpp"
#include "freecoder/core/config.hpp"
#include "freecoder/core/event_bus.hpp"
#include "freecoder/core/result.hpp"

namespace freecoder::agent {

/// One entry in a fallback chain: a provider plus an optional model override
/// applied to each request routed to it.
struct FallbackEntry {
  std::shared_ptr<ModelProvider> provider;
  std::string model;
};

/// Tries a sequence of providers in order, falling through to the next on a
/// retryable error (`Unavailable`, `Timeout`, `ResourceExhausted`).
class FallbackProvider final : public ModelProvider {
 public:
  explicit FallbackProvider(std::vector<FallbackEntry> entries,
                            std::shared_ptr<core::EventBus> bus = nullptr);

  [[nodiscard]] std::string_view id() const noexcept override { return id_; }

  [[nodiscard]] core::Result<GenerateResponse> generate(
      const GenerateRequest& request, core::CancellationToken cancellation) override;

  [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }

  /// True if an error code should trigger a fallback to the next provider.
  [[nodiscard]] static bool retryable(core::ErrorCode code) noexcept;

 private:
  std::vector<FallbackEntry> entries_;
  std::string id_;
  std::shared_ptr<core::EventBus> bus_;
};

/// A provider selection resolved from config or the CLI.
struct ProviderSpec {
  std::string provider;  ///< openrouter, anthropic, openai, llama, ...
  std::string model;
  std::string base_url;  ///< Optional override.
  std::string api_key;

  // Sampling / request parameters. Negative values (and false) leave the
  // provider default in place.
  double temperature = -1.0;
  double top_p = -1.0;
  int max_tokens = -1;
  bool stream = false;
};

/// Build a single provider instance from a spec.
[[nodiscard]] core::Result<std::shared_ptr<ModelProvider>> make_provider(
    const ProviderSpec& spec, HttpClient& http, std::shared_ptr<core::EventBus> bus);

/// Build a provider, adding registry-derived fallbacks for the primary model.
///
/// The returned object is a `FallbackProvider` when fallbacks exist, otherwise
/// the single provider itself.
[[nodiscard]] core::Result<std::shared_ptr<ModelProvider>> make_provider_with_fallbacks(
    const ProviderSpec& primary, const ModelRegistry& registry, HttpClient& http,
    std::shared_ptr<core::EventBus> bus, std::size_t max_fallbacks = 2);

/// Resolve a `ProviderSpec` from the layered application config.
[[nodiscard]] core::Result<ProviderSpec> provider_spec_from(
    const core::Config& config, std::string_view provider_override = {});

}  // namespace freecoder::agent