#include "freecoder/agent/registry.hpp"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace freecoder::agent {

void ModelRegistry::add(ModelInfo info) {
  const std::string id = info.id;
  for (const auto& alias : info.aliases) {
    aliases_[alias] = id;
  }
  models_.insert_or_assign(id, std::move(info));
}

std::optional<ModelInfo> ModelRegistry::find(std::string_view id) const {
  if (auto it = models_.find(std::string(id)); it != models_.end()) {
    return it->second;
  }
  if (auto alias = aliases_.find(std::string(id)); alias != aliases_.end()) {
    if (auto it = models_.find(alias->second); it != models_.end()) {
      return it->second;
    }
  }
  return std::nullopt;
}

bool ModelRegistry::contains(std::string_view id) const {
  return find(id).has_value();
}

std::vector<ModelInfo> ModelRegistry::list() const {
  std::vector<ModelInfo> out;
  out.reserve(models_.size());
  for (const auto& [id, info] : models_) {
    out.push_back(info);
  }
  std::sort(out.begin(), out.end(),
            [](const ModelInfo& a, const ModelInfo& b) { return a.id < b.id; });
  return out;
}

std::vector<ModelInfo> ModelRegistry::fallback_chain(std::string_view preferred,
                                                     std::size_t limit) const {
  std::vector<ModelInfo> chain;
  if (limit == 0) {
    return chain;
  }

  const auto preferred_info = find(preferred);
  if (!preferred_info) {
    return chain;  // unknown ids yield an empty chain
  }
  chain.push_back(*preferred_info);
  const std::string provider = preferred_info->provider;

  // Candidates: same provider first (closest behaviour), then everything else.
  std::vector<ModelInfo> same_provider;
  std::vector<ModelInfo> others;
  for (const auto& info : list()) {
    if (info.id == preferred_info->id) {
      continue;
    }
    if (info.provider == provider) {
      same_provider.push_back(info);
    } else {
      others.push_back(info);
    }
  }

  auto by_context = [](const ModelInfo& a, const ModelInfo& b) {
    if (a.context_window != b.context_window) {
      return a.context_window > b.context_window;
    }
    return a.id < b.id;
  };
  std::sort(same_provider.begin(), same_provider.end(), by_context);
  std::sort(others.begin(), others.end(), by_context);

  for (const auto& info : same_provider) {
    if (chain.size() >= limit) {
      break;
    }
    chain.push_back(info);
  }
  for (const auto& info : others) {
    if (chain.size() >= limit) {
      break;
    }
    chain.push_back(info);
  }
  return chain;
}

ModelRegistry ModelRegistry::with_defaults() {
  ModelRegistry registry;
  // Prices are indicative (USD per 1M tokens) and may drift; refresh as needed.

  registry.add(ModelInfo{
      .id = "openai/gpt-4o-mini",
      .provider = "openrouter",
      .display_name = "GPT-4o mini",
      .context_window = 128000,
      .max_output_tokens = 16384,
      .supports_tools = true,
      .supports_vision = true,
      .prompt_price = 0.15,
      .completion_price = 0.60,
      .aliases = {"gpt-4o-mini"},
  });

  registry.add(ModelInfo{
      .id = "openai/gpt-4o",
      .provider = "openrouter",
      .display_name = "GPT-4o",
      .context_window = 128000,
      .max_output_tokens = 16384,
      .supports_tools = true,
      .supports_vision = true,
      .prompt_price = 2.50,
      .completion_price = 10.00,
      .aliases = {"gpt-4o"},
  });

  registry.add(ModelInfo{
      .id = "anthropic/claude-3.5-sonnet",
      .provider = "openrouter",
      .display_name = "Claude 3.5 Sonnet",
      .context_window = 200000,
      .max_output_tokens = 8192,
      .supports_tools = true,
      .supports_vision = true,
      .prompt_price = 3.00,
      .completion_price = 15.00,
      .aliases = {},
  });

  registry.add(ModelInfo{
      .id = "claude-3-5-sonnet-latest",
      .provider = "anthropic",
      .display_name = "Claude 3.5 Sonnet (Anthropic)",
      .context_window = 200000,
      .max_output_tokens = 8192,
      .supports_tools = true,
      .supports_vision = true,
      .prompt_price = 3.00,
      .completion_price = 15.00,
      .aliases = {"claude-3.5-sonnet"},
  });

  registry.add(ModelInfo{
      .id = "claude-3-5-haiku-latest",
      .provider = "anthropic",
      .display_name = "Claude 3.5 Haiku (Anthropic)",
      .context_window = 200000,
      .max_output_tokens = 8192,
      .supports_tools = true,
      .supports_vision = false,
      .prompt_price = 0.80,
      .completion_price = 4.00,
      .aliases = {"claude-3.5-haiku"},
  });

  registry.add(ModelInfo{
      .id = "meta-llama/llama-3.1-70b-instruct",
      .provider = "openrouter",
      .display_name = "Llama 3.1 70B Instruct",
      .context_window = 131072,
      .max_output_tokens = 8192,
      .supports_tools = true,
      .supports_vision = false,
      .prompt_price = 0.52,
      .completion_price = 0.75,
      .aliases = {"llama-3.1-70b"},
  });

  registry.add(ModelInfo{
      .id = "local",
      .provider = "llama",
      .display_name = "Local llama.cpp server",
      .context_window = 0,
      .max_output_tokens = 0,
      .supports_tools = true,
      .supports_vision = false,
      .aliases = {"llama-server", "local-llama"},
  });

  return registry;
}

}  // namespace freecoder::agent