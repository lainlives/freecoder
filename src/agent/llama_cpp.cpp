#include "freecoder/agent/llama_cpp.hpp"

#include <cstdlib>
#include <string>

#if !defined(_WIN32)
#include <dlfcn.h>
#endif

namespace freecoder::agent {
namespace {

/// Candidate shared-library names for libllama, in priority order.
[[nodiscard]] const char* const* candidate_names() {
  static const char* const names[] = {
#if defined(_WIN32)
      "llama.dll",
#elif defined(__APPLE__)
      "libllama.dylib",
      "libllama.so",
#else
      "libllama.so",
      "libllama.so.0",
#endif
      nullptr,
  };
  return names;
}

}  // namespace

std::string LlamaCppProvider::library_path() {
#if defined(_WIN32)
  const char* env = std::getenv("FREECODER_LLAMA_LIB");
  return env != nullptr ? std::string(env) : std::string{};
#else
  if (const char* env = std::getenv("FREECODER_LLAMA_LIB"); env != nullptr) {
    return env;
  }
  for (const char* const* it = candidate_names(); *it != nullptr; ++it) {
    void* handle = ::dlopen(*it, RTLD_NOW | RTLD_LOCAL);
    if (handle != nullptr) {
      ::dlclose(handle);
      return *it;
    }
  }
  return {};
#endif
}

bool LlamaCppProvider::library_available() {
#if defined(_WIN32)
  return false;
#else
  const std::string path = library_path();
  if (path.empty()) {
    return false;
  }
  void* handle = ::dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
  if (handle == nullptr) {
    return false;
  }
  // A sentinel symbol that any modern libllama exports.
  const bool ok = ::dlsym(handle, "llama_backend_init") != nullptr;
  ::dlclose(handle);
  return ok;
#endif
}

LlamaCppProvider::LlamaCppProvider(LlamaCppConfig config) : config_(std::move(config)) {}

core::Result<GenerateResponse> LlamaCppProvider::generate(
    const GenerateRequest& /*request*/, core::CancellationToken /*cancellation*/) {
  if (config_.model_path.empty()) {
    return core::fail(core::ErrorCode::InvalidArgument, "llama.cpp provider requires a model path");
  }
  if (!library_available()) {
    return core::fail(core::ErrorCode::Unavailable,
                      "libllama not found; the in-process binding needs a llama.cpp build "
                      "(set FREECODER_LLAMA_LIB to its path). Alternatively run llama-server "
                      "and use --provider llama.");
  }
  return core::fail(core::ErrorCode::FailedPrecondition,
                    "in-process llama.cpp inference is not implemented yet; start llama-server "
                    "and use --provider llama (OpenAI-compatible) instead");
}

}  // namespace freecoder::agent