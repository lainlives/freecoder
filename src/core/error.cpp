#include "freecoder/core/error.hpp"

namespace freecoder::core {

std::string_view to_string(ErrorCode code) noexcept {
  switch (code) {
    case ErrorCode::Ok:
      return "ok";
    case ErrorCode::Unknown:
      return "unknown";
    case ErrorCode::InvalidArgument:
      return "invalid_argument";
    case ErrorCode::NotFound:
      return "not_found";
    case ErrorCode::AlreadyExists:
      return "already_exists";
    case ErrorCode::PermissionDenied:
      return "permission_denied";
    case ErrorCode::Unauthenticated:
      return "unauthenticated";
    case ErrorCode::FailedPrecondition:
      return "failed_precondition";
    case ErrorCode::Timeout:
      return "timeout";
    case ErrorCode::Unavailable:
      return "unavailable";
    case ErrorCode::Cancelled:
      return "cancelled";
    case ErrorCode::ResourceExhausted:
      return "resource_exhausted";
    case ErrorCode::Internal:
      return "internal";
  }
  return "unknown";
}

}  // namespace freecoder::core
