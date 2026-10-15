#pragma once

#include <compare>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "freecoder/core/result.hpp"

namespace freecoder::plugin {

/// A parsed semantic version (`MAJOR.MINOR.PATCH`).
///
/// Pre-release and build metadata are accepted on input but ignored for
/// ordering, which is sufficient for the plugin compatibility checks here.
struct Semver {
  int major = 0;
  int minor = 0;
  int patch = 0;

  friend bool operator==(const Semver&, const Semver&) = default;
  friend auto operator<=>(const Semver&, const Semver&) = default;

  [[nodiscard]] std::string to_string() const;
};

/// Parse `MAJOR.MINOR.PATCH` (a leading `v` and missing trailing components are
/// tolerated, e.g. `"1"` and `"v1.2"`).
[[nodiscard]] core::Result<Semver> parse_semver(std::string_view text);

/// True if `version` satisfies `constraint`.
///
/// A constraint is a comma-separated list of comparators, each of the form
/// `OP VERSION` where `OP` is one of `>=`, `<=`, `>`, `<`, `=` or omitted
/// (exact match), plus the shorthands `^` (compatible) and `~` (patch-level).
/// An empty constraint matches every version. Examples:
///
///   ">=0.1.0"        at least 0.1.0
///   "^1.2.3"         >=1.2.3 and <2.0.0
///   "~1.2.3"         >=1.2.3 and <1.3.0
///   ">=1.0.0, <2.0"  range
[[nodiscard]] core::Result<bool> satisfies(const Semver& version, std::string_view constraint);

/// Convenience overload that parses `version` first.
[[nodiscard]] core::Result<bool> satisfies(std::string_view version, std::string_view constraint);

/// A dependency on another plugin and an optional version constraint.
struct PluginDependency {
  std::string id;
  std::string version_constraint;  ///< Empty means "any version".
};

/// A parsed `.freecoder.plugin` manifest.
struct PluginManifest {
  std::string id;                                ///< Required, unique plugin id.
  std::string name;                              ///< Human-readable name.
  std::string version = "0.0.0";                 ///< SemVer of this plugin.
  std::string author;                            ///< Author or organization.
  std::string description;                       ///< Short summary.
  std::string library;                           ///< Shared library, relative to the manifest.
  std::vector<PluginDependency> dependencies{};  ///< Required plugins.
  std::vector<std::string> capabilities{};       ///< Declared capability tags.
  std::filesystem::path source{};                ///< Manifest path on disk.

  /// Absolute path of `library`, resolved against the manifest's directory.
  [[nodiscard]] std::filesystem::path library_path() const;
};

/// Parse a manifest from JSON text. `source` (when provided) is used to resolve
/// a default library name if the manifest omits `library`.
[[nodiscard]] core::Result<PluginManifest> parse_manifest(std::string_view text,
                                                          const std::filesystem::path& source = {});

/// Read and parse a manifest file from disk.
[[nodiscard]] core::Result<PluginManifest> load_manifest(const std::filesystem::path& path);

/// The platform shared-library extension for plugins (`.so` / `.dylib` / `.dll`).
[[nodiscard]] std::string_view plugin_library_extension() noexcept;

}  // namespace freecoder::plugin
