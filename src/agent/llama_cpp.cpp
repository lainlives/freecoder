#include "freecoder/agent/llama_cpp.hpp"

#include <llama.h>

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "freecoder/agent/message.hpp"
#include "freecoder/core/event.hpp"
#include "freecoder/core/log.hpp"

namespace freecoder::agent {
namespace {

/// llama.cpp chat roles are plain strings.
[[nodiscard]] const char* role_name(Role role) noexcept {
  switch (role) {
    case Role::System:
      return "system";
    case Role::Assistant:
      return "assistant";
    case Role::Tool:
      return "tool";
    case Role::User:
      break;
  }
  return "user";
}

}  // namespace

struct LlamaCppProvider::Impl {
  LlamaCppConfig config;
  std::string provider_id = "llama.cpp";
  std::shared_ptr<core::EventBus> bus;
  llama_model* model = nullptr;
  llama_context* context = nullptr;
  std::string error;

  explicit Impl(LlamaCppConfig cfg) : config(std::move(cfg)) {
    if (!config.model_alias.empty()) {
      provider_id = config.model_alias;
    }
  }

  ~Impl() {
    if (context != nullptr) {
      llama_free(context);
    }
    if (model != nullptr) {
      llama_model_free(model);
    }
  }

  [[nodiscard]] bool load() {
    llama_backend_init();

    if (config.model_path.empty()) {
      error = "no model path configured";
      return false;
    }

    llama_model_params model_params = llama_model_default_params();
    model_params.n_gpu_layers = config.n_gpu_layers;

    model = llama_model_load_from_file(config.model_path.c_str(), model_params);
    if (model == nullptr) {
      error = "failed to load model: " + config.model_path;
      return false;
    }

    llama_context_params ctx_params = llama_context_default_params();
    ctx_params.n_ctx = static_cast<std::uint32_t>(config.n_ctx);
    ctx_params.n_batch = static_cast<std::uint32_t>(config.n_batch);
    if (config.n_threads > 0) {
      ctx_params.n_threads = config.n_threads;
      ctx_params.n_threads_batch = config.n_threads;
    }

    context = llama_init_from_model(model, ctx_params);
    if (context == nullptr) {
      error = "failed to create context";
      return false;
    }
    return true;
  }

  /// Build the formatted prompt for a message list.
  [[nodiscard]] core::Result<std::string> build_prompt(const std::vector<Message>& messages) const {
    const llama_vocab* vocab = llama_model_get_vocab(model);

    std::vector<std::string> contents;
    contents.reserve(messages.size());
    std::vector<llama_chat_message> chat;
    chat.reserve(messages.size());
    for (const auto& message : messages) {
      contents.push_back(message.text());
    }
    for (std::size_t i = 0; i < messages.size(); ++i) {
      chat.push_back(llama_chat_message{role_name(messages[i].role), contents[i].c_str()});
    }
    const char* tmpl = llama_model_chat_template(model, nullptr);

    const std::int32_t needed =
        llama_chat_apply_template(tmpl, chat.data(), chat.size(), true, nullptr, 0);
    if (needed < 0) {
      return core::fail(core::ErrorCode::FailedPrecondition,
                        "llama.cpp: model has no supported chat template");
    }
    std::string prompt(static_cast<std::size_t>(needed), '\0');
    const std::int32_t written =
        llama_chat_apply_template(tmpl, chat.data(), chat.size(), true, prompt.data(), needed);
    if (written < 0) {
      return core::fail(core::ErrorCode::Internal, "llama.cpp: failed to apply chat template");
    }
    (void)vocab;
    return prompt;
  }

  [[nodiscard]] core::Result<GenerateResponse> generate(const GenerateRequest& request,
                                                        core::CancellationToken cancellation) {
    if (model == nullptr || context == nullptr) {
      return core::fail(
          core::ErrorCode::FailedPrecondition,
          "llama.cpp model is not loaded" + (error.empty() ? std::string{} : ": " + error));
    }

    const llama_vocab* vocab = llama_model_get_vocab(model);

    auto prompt = build_prompt(request.messages);
    if (!prompt) {
      return std::unexpected(prompt.error());
    }

    // Tokenize (the first call returns the required size, possibly negative).
    std::int32_t n_tokens = llama_tokenize(
        vocab, prompt->data(), static_cast<std::int32_t>(prompt->size()), nullptr, 0, true, true);
    if (n_tokens < 0) {
      n_tokens = -n_tokens;
    }
    std::vector<llama_token> tokens(static_cast<std::size_t>(n_tokens));
    n_tokens = llama_tokenize(vocab, prompt->data(), static_cast<std::int32_t>(prompt->size()),
                              tokens.data(), n_tokens, true, true);
    if (n_tokens < 0) {
      return core::fail(core::ErrorCode::Internal, "llama.cpp: failed to tokenize prompt");
    }
    if (n_tokens > config.n_ctx) {
      return core::fail(core::ErrorCode::ResourceExhausted,
                        "llama.cpp: prompt exceeds the context window");
    }

    // Start from a clean cache: the prompt already carries the full history.
    llama_memory_clear(llama_get_memory(context), true);
    if (llama_decode(context, llama_batch_get_one(tokens.data(), n_tokens)) != 0) {
      return core::fail(core::ErrorCode::Internal, "llama.cpp: failed to evaluate the prompt");
    }

    auto sampler = std::unique_ptr<llama_sampler, decltype(&llama_sampler_free)>(
        llama_sampler_chain_init(llama_sampler_chain_default_params()), llama_sampler_free);
    if (!sampler) {
      return core::fail(core::ErrorCode::Internal, "llama.cpp: failed to create sampler");
    }
    llama_sampler_chain_add(sampler.get(), llama_sampler_init_top_k(config.top_k));
    llama_sampler_chain_add(sampler.get(),
                            llama_sampler_init_top_p(static_cast<float>(config.top_p), 1));
    llama_sampler_chain_add(sampler.get(),
                            llama_sampler_init_temp(static_cast<float>(config.temperature)));
    llama_sampler_chain_add(
        sampler.get(),
        llama_sampler_init_dist(config.seed < 0 ? LLAMA_DEFAULT_SEED
                                                : static_cast<std::uint32_t>(config.seed)));

    std::string text;
    int generated = 0;
    for (; generated < config.max_tokens; ++generated) {
      if (cancellation.is_cancelled()) {
        return core::fail(core::ErrorCode::Cancelled, "llama.cpp: cancelled");
      }

      llama_token id = llama_sampler_sample(sampler.get(), context, -1);
      if (llama_vocab_is_eog(vocab, id)) {
        break;
      }

      char buffer[256];
      std::int32_t piece_len = llama_token_to_piece(vocab, id, buffer, sizeof(buffer), 0, true);
      if (piece_len < 0) {
        std::vector<char> large(static_cast<std::size_t>(-piece_len));
        piece_len = llama_token_to_piece(vocab, id, large.data(),
                                         static_cast<std::int32_t>(large.size()), 0, true);
        if (piece_len > 0) {
          text.append(large.data(), static_cast<std::size_t>(piece_len));
        }
      } else if (piece_len > 0) {
        text.append(buffer, static_cast<std::size_t>(piece_len));
      }
      if (piece_len > 0 && bus) {
        bus->publish(core::Event{
            "model.delta",
            {{"text", text.substr(text.size() - static_cast<std::size_t>(piece_len))}}});
      }

      if (llama_decode(context, llama_batch_get_one(&id, 1)) != 0) {
        break;
      }
    }

    GenerateResponse response;
    response.message = Message::assistant({Part::make_text(text)}, provider_id);
    response.message.id = make_id("msg");
    response.finish_reason =
        generated >= config.max_tokens ? FinishReason::Length : FinishReason::Stop;
    response.prompt_tokens = n_tokens;
    response.completion_tokens = generated;
    return response;
  }
};

LlamaCppProvider::LlamaCppProvider(LlamaCppConfig config, std::shared_ptr<core::EventBus> bus)
    : impl_(std::make_unique<Impl>(std::move(config))) {
  impl_->bus = std::move(bus);
  if (!impl_->load()) {
    core::Log::logger()->warn("llama.cpp provider unavailable: {}", impl_->error);
  }
}

LlamaCppProvider::~LlamaCppProvider() = default;

std::string_view LlamaCppProvider::id() const noexcept {
  return impl_->provider_id;
}

bool LlamaCppProvider::ready() const noexcept {
  return impl_->model != nullptr && impl_->context != nullptr;
}

const std::string& LlamaCppProvider::load_error() const noexcept {
  return impl_->error;
}

core::Result<GenerateResponse> LlamaCppProvider::generate(const GenerateRequest& request,
                                                          core::CancellationToken cancellation) {
  return impl_->generate(request, cancellation);
}

}  // namespace freecoder::agent