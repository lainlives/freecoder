#pragma once

#include <memory>
#include <string>
#include <string_view>

#include "freecoder/agent/model.hpp"
#include "freecoder/core/cancellation.hpp"
#include "freecoder/core/event_bus.hpp"
#include "freecoder/core/result.hpp"

namespace freecoder::agent {

/// Configuration for the in-process llama.cpp provider.
struct LlamaCppConfig {
  std::string model_path;   ///< Path to a GGUF model file.
  std::string model_alias;  ///< Reported provider id (default "llama.cpp").
  int n_ctx = 4096;         ///< Context window size.
  int n_threads = 0;        ///< Worker threads (0 = auto).
  int n_batch = 512;        ///< Prompt batch size.
  int n_gpu_layers = 0;     ///< Layers to offload to GPU (0 = CPU only).
  int max_tokens = 512;     ///< Maximum tokens to generate per turn.
  int seed = -1;            ///< RNG seed (-1 = random).
  double temperature = 0.8;
  double top_p = 0.95;
  int top_k = 40;
  bool verbose = false;
};

/// An in-process llama.cpp model provider.
///
/// Loads a GGUF model via the llama.cpp C API and generates completions without
/// a network server. Streaming text is published on the optional event bus as
/// `model.delta` events, matching the HTTP providers.
class LlamaCppProvider final : public ModelProvider {
 public:
  explicit LlamaCppProvider(LlamaCppConfig config, std::shared_ptr<core::EventBus> bus = nullptr);
  ~LlamaCppProvider() override;

  LlamaCppProvider(const LlamaCppProvider&) = delete;
  LlamaCppProvider& operator=(const LlamaCppProvider&) = delete;
  LlamaCppProvider(LlamaCppProvider&&) = delete;
  LlamaCppProvider& operator=(LlamaCppProvider&&) = delete;

  [[nodiscard]] std::string_view id() const noexcept override;

  [[nodiscard]] bool ready() const noexcept;
  [[nodiscard]] const std::string& load_error() const noexcept;

  [[nodiscard]] core::Result<GenerateResponse> generate(
      const GenerateRequest& request, core::CancellationToken cancellation) override;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace freecoder::agent