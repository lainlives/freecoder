#pragma once

#include <filesystem>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "freecoder/core/result.hpp"

namespace freecoder::core {

/// Layered, validated configuration.
///
/// Resolution order (highest priority last, later sources win):
///   1. Built-in defaults
///   2. Project config file        (<root>/freecoder.json[c])
///   3. User config file           (~/.config/freecoder/config.json[c])
///   4. Environment variables      (FREECODER__SECTION__KEY)
///   5. Explicit programmatic overrides (merge())
///
/// The document is stored as JSON so plugin/tool sections can be added without
/// schema churn; typed accessors validate on read and return `Result`.
class Config {
 public:
  using json = nlohmann::json;

  Config();

  /// Load configuration using the standard search path rooted at `project_root`.
  [[nodiscard]] static Result<Config> load(const std::filesystem::path& project_root);

  /// Parse a config document from a JSON string.
  [[nodiscard]] static Result<Config> parse(std::string_view text);

  /// Merge another document over this one (later wins, objects deep-merged).
  void merge(const json& overlay);

  /// Typed lookup by dotted path, e.g. `"server.port"`.
  template <class T>
  [[nodiscard]] Result<T> get(std::string_view path) const;

  /// Raw JSON lookup by dotted path.
  [[nodiscard]] std::optional<json> find(std::string_view path) const;

  /// True if a value exists at the dotted path.
  [[nodiscard]] bool contains(std::string_view path) const;

  /// Access the full merged document.
  [[nodiscard]] const json& document() const noexcept { return doc_; }

  /// Directories that were successfully read, in ascending priority order.
  [[nodiscard]] const std::vector<std::filesystem::path>& sources() const noexcept {
    return sources_;
  }

 private:
  json doc_ = json::object();
  std::vector<std::filesystem::path> sources_{};
};

namespace detail {
[[nodiscard]] std::optional<nlohmann::json> resolve_path(const nlohmann::json& doc,
                                                         std::string_view dotted);
}  // namespace detail

template <class T>
Result<T> Config::get(std::string_view path) const {
  auto node = detail::resolve_path(doc_, path);
  if (!node) {
    return fail(ErrorCode::NotFound, "config key not found: " + std::string(path));
  }
  try {
    return node->get<T>();
  } catch (const json::exception& e) {
    return fail(ErrorCode::InvalidArgument,
                "config key '" + std::string(path) + "' has wrong type: " + e.what());
  }
}

// -- Environment resolution helpers (used by the loader) ---------------------

/// Convert `FREECODER__SERVER__PORT=8080` style variables into a nested JSON
/// overlay. Exposed for testing.
[[nodiscard]] nlohmann::json config_from_environment(const std::vector<std::string>& env_entries);

}  // namespace freecoder::core
