#include "freecoder/core/config.hpp"

#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace freecoder::core {
namespace {

constexpr std::string_view kEnvPrefix = "FREECODER__";

[[nodiscard]] Result<Config::json> parse_jsonc(std::string_view text, const std::string& origin) {
  try {
    return Config::json::parse(text, /*cb=*/nullptr, /*allow_exceptions=*/true,
                               /*ignore_comments=*/true);
  } catch (const Config::json::parse_error& e) {
    return fail(ErrorCode::InvalidArgument, "failed to parse " + origin + ": " + e.what());
  }
}

[[nodiscard]] bool read_file(const std::filesystem::path& path, std::string& out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    return false;
  }
  std::ostringstream buffer;
  buffer << in.rdbuf();
  out = buffer.str();
  return true;
}

/// Find the first existing config file in a directory.
[[nodiscard]] std::optional<std::filesystem::path> locate_config(const std::filesystem::path& dir) {
  for (const char* name : {"freecoder.json", "freecoder.jsonc", "config.json", "config.jsonc"}) {
    auto candidate = dir / name;
    std::error_code ec;
    if (std::filesystem::is_regular_file(candidate, ec)) {
      return candidate;
    }
  }
  return std::nullopt;
}

[[nodiscard]] std::filesystem::path user_config_dir() {
  if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg != nullptr) {
    return std::filesystem::path(xdg) / "freecoder";
  }
  if (const char* home = std::getenv("HOME"); home != nullptr) {
    return std::filesystem::path(home) / ".config" / "freecoder";
  }
  return {};
}

}  // namespace

namespace detail {

std::optional<nlohmann::json> resolve_path(const nlohmann::json& doc, std::string_view dotted) {
  const nlohmann::json* current = &doc;
  std::size_t start = 0;
  while (start <= dotted.size()) {
    const std::size_t dot = dotted.find('.', start);
    const std::string_view key =
        dotted.substr(start, dot == std::string_view::npos ? std::string_view::npos : dot - start);
    if (key.empty()) {
      return std::nullopt;
    }
    if (current->is_object()) {
      auto it = current->find(std::string(key));
      if (it == current->end()) {
        return std::nullopt;
      }
      current = &(*it);
    } else if (current->is_array() && key.size() == 1 && key.front() >= '0' && key.front() <= '9') {
      const auto index = static_cast<std::size_t>(key.front() - '0');
      if (index >= current->size()) {
        return std::nullopt;
      }
      current = &(*current)[index];
    } else {
      return std::nullopt;
    }
    if (dot == std::string_view::npos) {
      break;
    }
    start = dot + 1;
  }
  return *current;
}

}  // namespace detail

Config::Config() : doc_(json::object()) {}

Result<Config> Config::parse(std::string_view text) {
  auto parsed = parse_jsonc(text, "<string>");
  if (!parsed) {
    return std::unexpected(parsed.error());
  }
  if (!parsed->is_object()) {
    return fail(ErrorCode::InvalidArgument, "configuration root must be a JSON object");
  }
  Config config;
  config.doc_ = std::move(*parsed);
  return config;
}

Result<Config> Config::load(const std::filesystem::path& project_root) {
  Config config;

  auto overlay_file = [&config](const std::filesystem::path& path) -> Status {
    std::string text;
    if (!read_file(path, text)) {
      return {};
    }
    const std::string origin = path.string();
    auto parsed = parse_jsonc(text, origin);
    if (!parsed) {
      return std::unexpected(parsed.error());
    }
    if (!parsed->is_object()) {
      return fail(ErrorCode::InvalidArgument, "configuration root must be an object in " + origin);
    }
    config.merge(*parsed);
    config.sources_.push_back(path);
    return {};
  };

  if (auto root = locate_config(project_root)) {
    FREECODER_TRY(overlay_file(*root));
  }
  if (const auto user_dir = user_config_dir(); !user_dir.empty()) {
    if (auto user = locate_config(user_dir)) {
      FREECODER_TRY(overlay_file(*user));
    }
  }

  std::vector<std::string> env_entries;
  if (const char* const* env = ::environ; env != nullptr) {
    for (const char* const* it = env; *it != nullptr; ++it) {
      env_entries.emplace_back(*it);
    }
  }
  config.merge(config_from_environment(env_entries));

  return config;
}

void Config::merge(const json& overlay) {
  if (!overlay.is_object()) {
    return;
  }
  std::function<void(json&, const json&)> deep_merge = [&](json& target, const json& source) {
    for (auto it = source.begin(); it != source.end(); ++it) {
      if (it->is_object() && target.contains(it.key()) && target.at(it.key()).is_object()) {
        deep_merge(target[it.key()], *it);
      } else {
        target[it.key()] = *it;
      }
    }
  };
  deep_merge(doc_, overlay);
}

std::optional<Config::json> Config::find(std::string_view path) const {
  return detail::resolve_path(doc_, path);
}

bool Config::contains(std::string_view path) const {
  return detail::resolve_path(doc_, path).has_value();
}

nlohmann::json config_from_environment(const std::vector<std::string>& env_entries) {
  nlohmann::json overlay = nlohmann::json::object();
  for (const auto& entry : env_entries) {
    const auto eq = entry.find('=');
    if (eq == std::string::npos) {
      continue;
    }
    const std::string key = entry.substr(0, eq);
    if (!key.starts_with(kEnvPrefix)) {
      continue;
    }
    const std::string value = entry.substr(eq + 1);
    // Split the remainder on "__" into path segments, lowercased.
    std::vector<std::string> segments;
    std::string segment;
    for (std::size_t i = kEnvPrefix.size(); i < key.size(); ++i) {
      if (key[i] == '_' && i + 1 < key.size() && key[i + 1] == '_') {
        segments.push_back(segment);
        segment.clear();
        ++i;  // skip the second underscore
      } else {
        segment.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(key[i]))));
      }
    }
    segments.push_back(segment);
    if (segments.size() < 2) {
      continue;
    }

    // Best-effort typing: parse as JSON, otherwise treat as a string.
    nlohmann::json typed;
    try {
      typed = nlohmann::json::parse(value);
    } catch (const nlohmann::json::parse_error&) {
      typed = value;
    }

    nlohmann::json* cursor = &overlay;
    for (std::size_t i = 0; i + 1 < segments.size(); ++i) {
      if (!cursor->contains(segments[i]) || !cursor->at(segments[i]).is_object()) {
        (*cursor)[segments[i]] = nlohmann::json::object();
      }
      cursor = &(*cursor)[segments[i]];
    }
    (*cursor)[segments.back()] = std::move(typed);
  }
  return overlay;
}

}  // namespace freecoder::core
