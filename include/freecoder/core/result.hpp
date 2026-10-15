#pragma once

#include <concepts>
#include <expected>
#include <type_traits>
#include <utility>

#include "freecoder/core/error.hpp"

namespace freecoder::core {

/// A value-or-error result type used throughout the public API.
///
/// Modelled on `std::expected` so that callers get ergonomic monadic
/// composition while still carrying a typed `Error`.
template <class T>
using Result = std::expected<T, Error>;

/// The error-only variant, for operations that produce no value.
using Status = std::expected<void, Error>;

// -- Convenience constructors -------------------------------------------------

[[nodiscard]] inline std::unexpected<Error> fail(ErrorCode code, std::string message) {
  return std::unexpected(Error{code, std::move(message)});
}

/// Propagate an error from within a function returning a `Result`/`Status`.
#define FREECODER_TRY(expr)                       \
  do {                                            \
    auto _fc_result = (expr);                     \
    if (!_fc_result.has_value()) {                \
      return std::unexpected(_fc_result.error()); \
    }                                             \
  } while (false)

}  // namespace freecoder::core
