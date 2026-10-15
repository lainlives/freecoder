#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace freecoder::agent {

/// Capability and pricing metadata for a known model.
///
/// Prices are indicative (USD per 1M tokens) and are intended to be refreshed
/// from a provider catalogue; they are used for reporting and rough budgeting,
/// not billing.
struct ModelInfo {
  std::string id;        ///< Canonical id, e.g. "openai/gpt-4o-mini".
  std::string provider;  ///< Default provider kind: openrouter, anthropic, ...
  std::string display_name;
  int context_window = 0;     ///< Total context tokens.
  int max_output_tokens = 0;  ///< Maximum completion tokens.
  bool supports_tools = true;
  bool supports_streaming = true;
  bool supports_vision = false;
  double prompt_price = 0.0;         ///< USD per 1M prompt tokens.
  double completion_price = 0.0;     ///< USD per 1M completion tokens.
  std::vector<std::string> aliases;  ///< Short names, e.g. "gpt-4o-mini".
};

/// A registry of known models with lookup by id or alias.
class ModelRegistry {
 public:
  ModelRegistry() = default;

  /// Add (or replace) a model. Aliases must be unique across the registry.
  void add(ModelInfo info);

  /// Find a model by canonical id or alias.
  [[nodiscard]] std::optional<ModelInfo> find(std::string_view id) const;

  /// True if the id or alias is known.
  [[nodiscard]] bool contains(std::string_view id) const;

  /// All models, sorted by id.
  [[nodiscard]] std::vector<ModelInfo> list() const;

  [[nodiscard]] std::size_t size() const noexcept { return models_.size(); }

  /// A registry pre-populated with a small set of well-known models.
  [[nodiscard]] static ModelRegistry with_defaults();

  /// Ordered fallback candidates for `preferred`: the preferred model first
  /// (if known), then other models with the same or a compatible provider,
  /// highest-context first. Unknown ids yield an empty list.
  [[nodiscard]] std::vector<ModelInfo> fallback_chain(std::string_view preferred,
                                                      std::size_t limit = 3) const;

 private:
  std::unordered_map<std::string, ModelInfo> models_;     // keyed by canonical id
  std::unordered_map<std::string, std::string> aliases_;  // alias -> canonical
};

}  // namespace freecoder::agent