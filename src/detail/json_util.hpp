#pragma once

// Internal helpers shared by the tool implementations. Not installed and not
// part of the public API.

#include <nlohmann/json.hpp>
#include <string>
#include <string_view>

#include "freecoder/core/result.hpp"

namespace freecoder::detail {

/// Read a required string field from a JSON object.
///
/// Returns an `InvalidArgument` error naming the field when it is missing or
/// not a string.
[[nodiscard]] inline core::Result<std::string> require_string(const nlohmann::json& input,
                                                              std::string_view field) {
  if (!input.is_object() || !input.contains(field) || !input.at(field).is_string()) {
    return core::fail(core::ErrorCode::InvalidArgument,
                      "expected a string field '" + std::string(field) + "'");
  }
  return input.at(field).get<std::string>();
}

}  // namespace freecoder::detail
