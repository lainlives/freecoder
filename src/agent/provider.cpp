#include "freecoder/agent/provider.hpp"

#include <string>
#include <utility>
#include <vector>

#include "freecoder/agent/anthropic.hpp"
#include "freecoder/agent/openai_compat.hpp"
#include "freecoder/core/log.hpp"

namespace freecoder::agent {
namespace {

template <class T>
[[nodiscard]] std::optional<T> lookup(const core::Config& config, std::string_view path) {
  auto node = config.find(path);
  if (!node) {
    return std::nullopt;
  }
  try {
    return node->get<T>();
  } catch (const nlohmann::json::exception&) {
    return std::nullopt;
  }
}

}  // namespace

FallbackProvider::FallbackProvider(std::vector<FallbackEntry> entries,
                                   std::shared_ptr<core::EventBus> bus)
    : entries_(std::move(entries)), bus_(std::move(bus)) {
  id_ = entries_.empty() ? "fallback" : std::string(entries_.front().provider->id()) + "+fallback";
}

bool FallbackProvider::retryable(core::ErrorCode code) noexcept {
  switch (code) {
    case core::ErrorCode::Unavailable:
    case core::ErrorCode::Timeout:
    case core::ErrorCode::ResourceExhausted:
    case core::ErrorCode::Internal:
      return true;
    default:
      return false;
  }
}

core::Result<GenerateResponse> FallbackProvider::generate(const GenerateRequest& request,
                                                          core::CancellationToken cancellation) {
  if (entries_.empty()) {
    return core::fail(core::ErrorCode::FailedPrecondition, "no providers configured");
  }

  core::Error last = core::make_error(core::ErrorCode::Unknown, "no providers");
  for (std::size_t i = 0; i < entries_.size(); ++i) {
    if (cancellation.is_cancelled()) {
      return core::fail(core::ErrorCode::Cancelled, "cancelled");
    }
    GenerateRequest attempt = request;
    if (!entries_[i].model.empty()) {
      attempt.model = entries_[i].model;
    }

    auto result = entries_[i].provider->generate(attempt, cancellation);
    if (result) {
      return result;
    }
    last = result.error();

    const bool more = i + 1 < entries_.size();
    if (!more || !retryable(result.error().code())) {
      return std::unexpected(result.error());
    }

    if (bus_) {
      bus_->publish(core::Event{"provider.fallback",
                                {{"from", std::string(entries_[i].provider->id())},
                                 {"to", std::string(entries_[i + 1].provider->id())},
                                 {"code", std::string(core::to_string(result.error().code()))},
                                 {"message", result.error().message()}}});
    }
    core::Log::logger()->warn("provider '{}' failed ({}); trying fallback",
                              entries_[i].provider->id(), result.error().message());
  }
  return std::unexpected(last);
}

core::Result<std::shared_ptr<ModelProvider>> make_provider(const ProviderSpec& spec,
                                                           HttpClient& http,
                                                           std::shared_ptr<core::EventBus> bus) {
  const std::string kind = spec.provider.empty() ? "openai" : spec.provider;

  if (kind == "anthropic") {
    auto config = anthropic_config(spec.api_key, spec.model);
    if (!spec.base_url.empty()) {
      config.base_url = spec.base_url;
    }
    if (spec.temperature >= 0.0) {
      config.temperature = spec.temperature;
    }
    if (spec.top_p >= 0.0) {
      config.top_p = spec.top_p;
    }
    if (spec.max_tokens > 0) {
      config.max_tokens = spec.max_tokens;
    }
    if (config.model.empty()) {
      return core::fail(core::ErrorCode::FailedPrecondition,
                        "no model name configured (set model.name)");
    }
    return std::static_pointer_cast<ModelProvider>(
        std::make_shared<AnthropicProvider>(std::move(config), http, std::move(bus)));
  }

  OpenAICompatConfig config;
  if (kind == "openrouter" || kind == "open-router") {
    config = openrouter_config(spec.api_key, spec.model);
  } else if (kind == "llama" || kind == "llama-server") {
    config = llama_server_config(spec.base_url.empty() ? "http://127.0.0.1:8080/v1" : spec.base_url,
                                 spec.model);
  } else {
    config.id = kind;
    config.base_url = spec.base_url.empty() ? "http://127.0.0.1:8080/v1" : spec.base_url;
    config.api_key = spec.api_key;
    config.model = spec.model;
  }
  if (!spec.base_url.empty()) {
    config.base_url = spec.base_url;
  }
  if (!spec.api_key.empty()) {
    config.api_key = spec.api_key;
  }
  if (!spec.model.empty()) {
    config.model = spec.model;
  }
  if (spec.temperature >= 0.0) {
    config.temperature = spec.temperature;
  }
  if (spec.top_p >= 0.0) {
    config.top_p = spec.top_p;
  }
  if (spec.max_tokens > 0) {
    config.max_tokens = spec.max_tokens;
  }
  if (spec.stream) {
    config.stream = true;
  }
  if (config.model.empty()) {
    return core::fail(core::ErrorCode::FailedPrecondition,
                      "no model name configured (set model.name)");
  }
  return std::static_pointer_cast<ModelProvider>(
      std::make_shared<OpenAICompatibleProvider>(std::move(config), http, std::move(bus)));
}

core::Result<std::shared_ptr<ModelProvider>> make_provider_with_fallbacks(
    const ProviderSpec& primary, const ModelRegistry& registry, HttpClient& http,
    std::shared_ptr<core::EventBus> bus, std::size_t max_fallbacks) {
  auto first = make_provider(primary, http, bus);
  if (!first) {
    return std::unexpected(first.error());
  }

  std::vector<FallbackEntry> entries;
  entries.push_back(FallbackEntry{*first, primary.model});

  if (max_fallbacks > 0 && !primary.model.empty()) {
    const auto chain = registry.fallback_chain(primary.model, max_fallbacks + 1);
    for (const auto& info : chain) {
      if (entries.size() >= max_fallbacks + 1) {
        break;
      }
      if (info.id == primary.model || info.provider != primary.provider) {
        continue;  // only fall back within the same provider
      }
      ProviderSpec spec = primary;
      spec.model = info.id;
      auto provider = make_provider(spec, http, bus);
      if (provider) {
        entries.push_back(FallbackEntry{*provider, info.id});
      }
    }
  }

  if (entries.size() == 1) {
    return *first;
  }
  return std::static_pointer_cast<ModelProvider>(
      std::make_shared<FallbackProvider>(std::move(entries), bus));
}

core::Result<ProviderSpec> provider_spec_from(const core::Config& config,
                                              std::string_view provider_override) {
  ProviderSpec spec;
  spec.provider = !provider_override.empty()
                      ? std::string(provider_override)
                      : lookup<std::string>(config, "model.provider").value_or("openai");
  spec.model = lookup<std::string>(config, "model.name")
                   .value_or(lookup<std::string>(config, "model.model").value_or(""));
  spec.base_url = lookup<std::string>(config, "model.base_url").value_or("");
  spec.api_key = lookup<std::string>(config, "model.api_key").value_or("");
  spec.temperature = lookup<double>(config, "model.temperature").value_or(-1.0);
  spec.top_p = lookup<double>(config, "model.top_p").value_or(-1.0);
  spec.max_tokens = lookup<int>(config, "model.max_tokens").value_or(-1);
  spec.stream = lookup<bool>(config, "model.stream").value_or(false);
  if (spec.model.empty()) {
    return core::fail(core::ErrorCode::FailedPrecondition,
                      "no model name configured (set model.name)");
  }
  return spec;
}

}  // namespace freecoder::agent