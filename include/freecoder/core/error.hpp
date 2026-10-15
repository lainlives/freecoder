#pragma once

#include <string>
#include <string_view>
#include <utility>

namespace freecoder::core {

/// Stable, transport-agnostic error classification.
///
/// These codes intentionally mirror the error categories used across the
/// protocol surface so that they can be mapped onto HTTP status codes or
/// RPC error payloads without a second translation table.
enum class ErrorCode {
  Ok = 0,
  Unknown,
  InvalidArgument,
  NotFound,
  AlreadyExists,
  PermissionDenied,
  Unauthenticated,
  FailedPrecondition,
  Timeout,
  Unavailable,
  Cancelled,
  ResourceExhausted,
  Internal,
};

/// Human-readable name for an error code (used in logs and JSON payloads).
[[nodiscard]] std::string_view to_string(ErrorCode code) noexcept;

/// A lightweight, copyable error value with an optional detail string.
///
/// `Error` is deliberately small and cheap to pass by value. It is the error
/// half of `freecoder::core::Result`.
class Error {
 public:
  Error() = default;

  Error(ErrorCode code, std::string message) : code_(code), message_(std::move(message)) {}

  [[nodiscard]] ErrorCode code() const noexcept { return code_; }
  [[nodiscard]] const std::string& message() const noexcept { return message_; }

  /// True when this represents a real failure (i.e. not `ErrorCode::Ok`).
  [[nodiscard]] explicit operator bool() const noexcept { return code_ != ErrorCode::Ok; }

 private:
  ErrorCode code_{ErrorCode::Ok};
  std::string message_;
};

[[nodiscard]] inline Error make_error(ErrorCode code, std::string message) {
  return Error{code, std::move(message)};
}

}  // namespace freecoder::core
