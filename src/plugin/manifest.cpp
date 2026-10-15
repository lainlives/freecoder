#include "freecoder/plugin/manifest.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>

namespace freecoder::plugin {
namespace {

[[nodiscard]] std::string_view trim(std::string_view text) {
  const auto not_space = [](unsigned char c) { return std::isspace(c) == 0; };
  while (!text.empty() && !not_space(static_cast<unsigned char>(text.front()))) {
    text.remove_prefix(1);
  }
  while (!text.empty() && !not_space(static_cast<unsigned char>(text.back()))) {
    text.remove_suffix(1);
  }
  return text;
}

[[nodiscard]] std::vector<std::string_view> split(std::string_view text, char delimiter) {
  std::vector<std::string_view> parts;
  std::size_t start = 0;
  while (start <= text.size()) {
    const auto pos = text.find(delimiter, start);
    const auto end = pos == std::string_view::npos ? text.size() : pos;
    parts.push_back(text.substr(start, end - start));
    if (pos == std::string_view::npos) {
      break;
    }
    start = pos + 1;
  }
  return parts;
}

[[nodiscard]] bool parse_component(std::string_view text, int& out) {
  if (text.empty()) {
    return false;
  }
  int value = 0;
  for (const char c : text) {
    if (std::isdigit(static_cast<unsigned char>(c)) == 0) {
      return false;
    }
    value = value * 10 + (c - '0');
  }
  out = value;
  return true;
}

[[nodiscard]] Semver upper_bound_caret(const Semver& lower) {
  if (lower.major > 0) {
    return Semver{lower.major + 1, 0, 0};
  }
  if (lower.minor > 0) {
    return Semver{0, lower.minor + 1, 0};
  }
  return Semver{0, 0, lower.patch + 1};
}

[[nodiscard]] Semver upper_bound_tilde(const Semver& lower) {
  return Semver{lower.major, lower.minor + 1, 0};
}

[[nodiscard]] core::Result<bool> apply_comparator(const Semver& version, std::string_view token) {
  token = trim(token);
  if (token.empty()) {
    return true;
  }

  enum class Op { Exact, Gt, Ge, Lt, Le, Caret, Tilde };
  Op op = Op::Exact;
  if (token.front() == '^') {
    op = Op::Caret;
    token.remove_prefix(1);
  } else if (token.front() == '~') {
    op = Op::Tilde;
    token.remove_prefix(1);
  } else if (token.size() >= 2 && token[0] == '>' && token[1] == '=') {
    op = Op::Ge;
    token.remove_prefix(2);
  } else if (token.size() >= 2 && token[0] == '<' && token[1] == '=') {
    op = Op::Le;
    token.remove_prefix(2);
  } else if (token.front() == '>') {
    op = Op::Gt;
    token.remove_prefix(1);
  } else if (token.front() == '<') {
    op = Op::Lt;
    token.remove_prefix(1);
  } else if (token.front() == '=') {
    op = Op::Exact;
    token.remove_prefix(1);
  }

  auto bound = parse_semver(trim(token));
  if (!bound) {
    return std::unexpected(bound.error());
  }

  switch (op) {
    case Op::Exact:
      return version == *bound;
    case Op::Gt:
      return version > *bound;
    case Op::Ge:
      return version >= *bound;
    case Op::Lt:
      return version < *bound;
    case Op::Le:
      return version <= *bound;
    case Op::Caret:
      return version >= *bound && version < upper_bound_caret(*bound);
    case Op::Tilde:
      return version >= *bound && version < upper_bound_tilde(*bound);
  }
  return false;
}

}  // namespace

std::string Semver::to_string() const {
  return std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(patch);
}

core::Result<Semver> parse_semver(std::string_view text) {
  text = trim(text);
  if (!text.empty() && (text.front() == 'v' || text.front() == 'V')) {
    text.remove_prefix(1);
  }
  // Drop pre-release / build metadata; only the numeric core matters here.
  if (const auto pos = text.find_first_of("-+"); pos != std::string_view::npos) {
    text = text.substr(0, pos);
  }
  if (text.empty()) {
    return core::fail(core::ErrorCode::InvalidArgument, "empty version string");
  }

  const auto parts = split(text, '.');
  if (parts.size() > 3) {
    return core::fail(core::ErrorCode::InvalidArgument, "invalid version: " + std::string(text));
  }

  Semver version;
  for (std::size_t i = 0; i < parts.size(); ++i) {
    int value = 0;
    if (!parse_component(parts[i], value)) {
      return core::fail(core::ErrorCode::InvalidArgument, "invalid version: " + std::string(text));
    }
    if (i == 0) {
      version.major = value;
    } else if (i == 1) {
      version.minor = value;
    } else {
      version.patch = value;
    }
  }
  return version;
}

core::Result<bool> satisfies(const Semver& version, std::string_view constraint) {
  constraint = trim(constraint);
  if (constraint.empty()) {
    return true;
  }
  for (const auto token : split(constraint, ',')) {
    if (trim(token).empty()) {
      continue;
    }
    auto result = apply_comparator(version, token);
    if (!result) {
      return std::unexpected(result.error());
    }
    if (!*result) {
      return false;
    }
  }
  return true;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
core::Result<bool> satisfies(std::string_view version, std::string_view constraint) {
  auto parsed = parse_semver(version);
  if (!parsed) {
    return std::unexpected(parsed.error());
  }
  return satisfies(*parsed, constraint);
}

std::string_view plugin_library_extension() noexcept {
#if defined(_WIN32)
  return ".dll";
#elif defined(__APPLE__)
  return ".dylib";
#else
  return ".so";
#endif
}

namespace {

/// Derive the default library name from a manifest filename, e.g.
/// `filetools.freecoder.plugin` -> `filetools.so`.
[[nodiscard]] std::string default_library_name(const std::filesystem::path& source) {
  constexpr std::string_view kSuffix = ".freecoder.plugin";
  std::string stem = source.filename().string();
  if (stem.size() > kSuffix.size() && stem.ends_with(kSuffix)) {
    stem.resize(stem.size() - kSuffix.size());
  } else {
    stem = source.stem().string();
  }
  return stem + std::string(plugin_library_extension());
}

[[nodiscard]] core::Result<PluginDependency> parse_dependency(const nlohmann::json& node) {
  PluginDependency dependency;
  if (node.is_string()) {
    dependency.id = node.get<std::string>();
  } else if (node.is_object()) {
    if (!node.contains("id") || !node["id"].is_string()) {
      return core::fail(core::ErrorCode::InvalidArgument, "dependency entry is missing 'id'");
    }
    dependency.id = node["id"].get<std::string>();
    if (node.contains("version") && node["version"].is_string()) {
      dependency.version_constraint = node["version"].get<std::string>();
    }
  } else {
    return core::fail(core::ErrorCode::InvalidArgument,
                      "dependency entry must be a string or object");
  }
  if (dependency.id.empty()) {
    return core::fail(core::ErrorCode::InvalidArgument, "dependency id must not be empty");
  }
  return dependency;
}

}  // namespace

std::filesystem::path PluginManifest::library_path() const {
  std::filesystem::path lib(library);
  if (lib.is_absolute() || source.empty()) {
    return lib;
  }
  return source.parent_path() / lib;
}

core::Result<PluginManifest> parse_manifest(std::string_view text,
                                            const std::filesystem::path& source) {
  nlohmann::json doc;
  try {
    doc = nlohmann::json::parse(text);
  } catch (const nlohmann::json::parse_error& e) {
    return core::fail(core::ErrorCode::InvalidArgument,
                      "invalid manifest JSON: " + std::string(e.what()));
  }
  if (!doc.is_object()) {
    return core::fail(core::ErrorCode::InvalidArgument, "manifest root must be an object");
  }

  PluginManifest manifest;
  manifest.source = source;

  const auto read_string = [&](std::string_view key, std::string& out) -> core::Status {
    if (!doc.contains(key)) {
      return {};
    }
    if (!doc[key].is_string()) {
      return core::fail(core::ErrorCode::InvalidArgument,
                        "manifest field '" + std::string(key) + "' must be a string");
    }
    out = doc[key].get<std::string>();
    return {};
  };

  if (!doc.contains("id") || !doc["id"].is_string() || doc["id"].get<std::string>().empty()) {
    return core::fail(core::ErrorCode::InvalidArgument, "manifest is missing a non-empty 'id'");
  }
  manifest.id = doc["id"].get<std::string>();

  FREECODER_TRY(read_string("name", manifest.name));
  FREECODER_TRY(read_string("version", manifest.version));
  FREECODER_TRY(read_string("author", manifest.author));
  FREECODER_TRY(read_string("description", manifest.description));
  FREECODER_TRY(read_string("library", manifest.library));

  if (auto parsed = parse_semver(manifest.version); !parsed) {
    return std::unexpected(parsed.error());
  }

  if (doc.contains("capabilities")) {
    if (!doc["capabilities"].is_array()) {
      return core::fail(core::ErrorCode::InvalidArgument, "'capabilities' must be an array");
    }
    for (const auto& entry : doc["capabilities"]) {
      if (!entry.is_string()) {
        return core::fail(core::ErrorCode::InvalidArgument, "capability entries must be strings");
      }
      manifest.capabilities.push_back(entry.get<std::string>());
    }
  }

  if (doc.contains("dependencies")) {
    if (!doc["dependencies"].is_array()) {
      return core::fail(core::ErrorCode::InvalidArgument, "'dependencies' must be an array");
    }
    for (const auto& entry : doc["dependencies"]) {
      auto dependency = parse_dependency(entry);
      if (!dependency) {
        return std::unexpected(dependency.error());
      }
      manifest.dependencies.push_back(std::move(*dependency));
    }
  }

  if (manifest.library.empty() && !source.empty()) {
    manifest.library = default_library_name(source);
  }
  return manifest;
}

core::Result<PluginManifest> load_manifest(const std::filesystem::path& path) {
  std::ifstream input(path);
  if (!input) {
    return core::fail(core::ErrorCode::NotFound, "cannot open manifest: " + path.string());
  }
  std::ostringstream buffer;
  buffer << input.rdbuf();
  return parse_manifest(buffer.str(), path);
}

}  // namespace freecoder::plugin
