#pragma once

#include <string>
#include <string_view>

#include "freecoder/agent/model.hpp"
#include "freecoder/core/result.hpp"

namespace freecoder::agent {

/// Configuration for an in-process llama.cpp model.
struct LlamaCppConfig {
  std::string id = "llama.cpp";
  std::string model_path;  ///< Path to a GGUF model file.
  int context_size = 4096;
  int threads = 0;  ///< 0 = hardware concurrency.
  int max_tokens = 512;
  double temperature = 0.8;
  bool gpu = false;
};

/// An in-process llama.cpp provider.
///
/// The llama.cpp C API is loaded dynamically at runtime (via `dlopen`) so that
/// freecoder builds without a hard dependency on libllama. When the library is
/// not present, `generate` fails with a clear `Unavailable` error and callers
/// should use the out-of-process `llama-server` route instead
/// (`--provider llama`), which is fully supported.
///
/// Status: scaffolding. Library discovery is implemented; the in-process
/// inference loop is not yet wired and reports `FailedPrecondition`.
class LlamaCppProvider final : public ModelProvider {
 public:
  explicit LlamaCppProvider(LlamaCppConfig config);

  [[nodiscard]] std::string_view id() const noexcept override { return config_.id; }

  [[nodiscard]] core::Result<GenerateResponse> generate(
      const GenerateRequest& request, core::CancellationToken cancellation) override;

  [[nodiscard]] const LlamaCppConfig& config() const noexcept { return config_; }

  /// True if a compatible libllama shared library could be loaded.
  [[nodiscard]] static bool library_available();

  /// The resolved path of the shared library, or empty if not found.
  [[nodiscard]] static std::string library_path();

 private:
  LlamaCppConfig config_;
};

}  // namespace freecoder::agent