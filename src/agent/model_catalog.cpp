#include "freecoder/agent/model_catalog.hpp"

#include <algorithm>
#include <cstdlib>
#include <nlohmann/json.hpp>
#include <string>

namespace freecoder::agent {
namespace {

namespace json = nlohmann;

/// Convert an OpenRouter price (USD per token, string or number) to
/// USD per million tokens. Missing or unparsable values yield 0.
[[nodiscard]] double price_per_million(const nlohmann::json& pricing, std::string_view key) {
  if (!pricing.is_object() || !pricing.contains(key)) {
    return 0.0;
  }
  const auto& value = pricing.at(key);
  double per_token = 0.0;
  if (value.is_number()) {
    per_token = value.get<double>();
  } else if (value.is_string()) {
    try {
      per_token = std::stod(value.get<std::string>());
    } catch (const std::exception&) {
      return 0.0;
    }
  }
  return per_token * 1'000'000.0;
}

[[nodiscard]] bool has_string(const nlohmann::json& array, std::string_view needle) {
  if (!array.is_array()) {
    return false;
  }
  return std::any_of(array.begin(), array.end(), [&](const nlohmann::json& entry) {
    return entry.is_string() && entry.get<std::string>() == needle;
  });
}

/// True when the model can return text, i.e. it is usable as a chat model.
[[nodiscard]] bool emits_text(const nlohmann::json& architecture) {
  if (!architecture.is_object() || !architecture.contains("output_modalities")) {
    return true;  // Absent metadata: keep the model rather than hide it.
  }
  return has_string(architecture.at("output_modalities"), "text");
}

[[nodiscard]] int positive_int(const nlohmann::json& value) {
  if (value.is_number_integer()) {
    const auto number = value.get<std::int64_t>();
    return number > 0 ? static_cast<int>(number) : 0;
  }
  return 0;
}

}  // namespace

std::string openrouter_api_key_from_env() {
  if (const char* key = std::getenv("OPENROUTER_API_KEY"); key != nullptr) {
    return key;
  }
  return {};
}

core::Result<std::vector<ModelInfo>> parse_openrouter_models(std::string_view body) {
  nlohmann::json doc;
  try {
    doc = nlohmann::json::parse(body);
  } catch (const nlohmann::json::parse_error& e) {
    return core::fail(core::ErrorCode::InvalidArgument,
                      "invalid OpenRouter models response: " + std::string(e.what()));
  }
  if (!doc.is_object() || !doc.contains("data") || !doc["data"].is_array()) {
    return core::fail(core::ErrorCode::InvalidArgument,
                      "OpenRouter models response is missing the 'data' array");
  }

  std::vector<ModelInfo> models;
  models.reserve(doc["data"].size());
  for (const auto& entry : doc["data"]) {
    if (!entry.is_object() || !entry.contains("id") || !entry["id"].is_string()) {
      continue;
    }
    const std::string id = entry["id"].get<std::string>();
    if (id.empty()) {
      continue;
    }

    const nlohmann::json architecture =
        entry.contains("architecture") ? entry["architecture"] : nlohmann::json::object();
    if (!emits_text(architecture)) {
      continue;
    }

    ModelInfo info;
    info.id = id;
    info.provider = "openrouter";
    info.display_name = entry.value("name", id);
    info.context_window = positive_int(entry.value("context_length", nlohmann::json(0)));

    if (entry.contains("top_provider") && entry["top_provider"].is_object()) {
      info.max_output_tokens =
          positive_int(entry["top_provider"].value("max_completion_tokens", nlohmann::json(0)));
    }

    const nlohmann::json pricing =
        entry.contains("pricing") ? entry["pricing"] : nlohmann::json::object();
    info.prompt_price = price_per_million(pricing, "prompt");
    info.completion_price = price_per_million(pricing, "completion");

    info.supports_tools =
        has_string(entry.value("supported_parameters", nlohmann::json::array()), "tools");
    info.supports_vision =
        has_string(architecture.value("input_modalities", nlohmann::json::array()), "image");
    models.push_back(std::move(info));
  }
  return models;
}

core::Result<std::vector<ModelInfo>> fetch_openrouter_models(HttpClient& http,
                                                             std::string_view api_key,
                                                             std::chrono::milliseconds timeout) {
  HttpRequest request;
  request.method = "GET";
  request.url = std::string(kOpenRouterModelsUrl);
  request.connect_timeout = timeout;
  request.timeout = timeout;
  request.headers.push_back({"Accept", "application/json"});
  if (!api_key.empty()) {
    request.headers.push_back({"Authorization", "Bearer " + std::string(api_key)});
  }

  auto response = http.perform(request);
  if (!response) {
    return std::unexpected(response.error());
  }
  if (!response->transport_ok()) {
    return core::fail(core::ErrorCode::Unavailable,
                      "OpenRouter request failed: " + response->error);
  }
  if (response->status < 200 || response->status >= 300) {
    return core::fail(core::ErrorCode::Unavailable,
                      "OpenRouter returned HTTP " + std::to_string(response->status));
  }
  return parse_openrouter_models(response->body);
}

core::Result<std::vector<std::string>> parse_model_ids(std::string_view body) {
  nlohmann::json doc;
  try {
    doc = nlohmann::json::parse(body);
  } catch (const nlohmann::json::parse_error& e) {
    return core::fail(core::ErrorCode::InvalidArgument,
                      "invalid model list response: " + std::string(e.what()));
  }
  const nlohmann::json* array = nullptr;
  if (doc.is_object() && doc.contains("data") && doc.at("data").is_array()) {
    array = &doc.at("data");
  } else if (doc.is_object() && doc.contains("models") && doc.at("models").is_array()) {
    array = &doc.at("models");
  } else {
    return core::fail(core::ErrorCode::InvalidArgument,
                      "model list response has no 'data' or 'models' array");
  }

  std::vector<std::string> ids;
  ids.reserve(array->size());
  for (const auto& entry : *array) {
    if (entry.is_string()) {
      ids.push_back(entry.get<std::string>());
    } else if (entry.is_object() && entry.contains("id") && entry.at("id").is_string()) {
      ids.push_back(entry.at("id").get<std::string>());
    }
  }
  return ids;
}

core::Result<std::vector<std::string>> fetch_provider_models(HttpClient& http,
                                                             const ProviderSpec& spec,
                                                             std::chrono::milliseconds timeout) {
  const std::string& provider = spec.provider;
  if (provider == "openrouter" || provider == "open-router") {
    auto models = fetch_openrouter_models(http, spec.api_key, timeout);
    if (!models) {
      return std::unexpected(models.error());
    }
    std::vector<std::string> ids;
    ids.reserve(models->size());
    for (const auto& model : *models) {
      ids.push_back(model.id);
    }
    return ids;
  }

  std::string base;
  HttpRequest request;
  request.method = "GET";
  request.connect_timeout = timeout;
  request.timeout = timeout;
  request.headers.push_back({"Accept", "application/json"});

  if (provider == "anthropic") {
    base = spec.base_url.empty() ? "https://api.anthropic.com" : spec.base_url;
    if (constexpr std::string_view kSuffix = "/v1";
        base.size() >= kSuffix.size() && base.ends_with(kSuffix)) {
      base.resize(base.size() - kSuffix.size());
    }
    request.url = base + "/v1/models";
    request.headers.push_back({"anthropic-version", "2023-06-01"});
    if (!spec.api_key.empty()) {
      request.headers.push_back({"x-api-key", spec.api_key});
    }
  } else {
    base = spec.base_url.empty() ? "http://127.0.0.1:8080/v1" : spec.base_url;
    request.url = base + "/models";
    if (!spec.api_key.empty()) {
      request.headers.push_back({"Authorization", "Bearer " + spec.api_key});
    }
  }

  auto response = http.perform(request);
  if (!response) {
    return std::unexpected(response.error());
  }
  if (!response->transport_ok()) {
    return core::fail(core::ErrorCode::Unavailable,
                      "model list request failed: " + response->error);
  }
  if (response->status < 200 || response->status >= 300) {
    return core::fail(core::ErrorCode::Unavailable,
                      "model list returned HTTP " + std::to_string(response->status));
  }
  return parse_model_ids(response->body);
}

ModelCatalogue& ModelCatalogue::configure(HttpClient* http, std::chrono::milliseconds ttl,
                                          std::chrono::milliseconds timeout, std::string api_key) {
  std::lock_guard lock(mutex_);
  http_ = http;
  ttl_ = ttl;
  timeout_ = timeout;
  api_key_ = std::move(api_key);
  fresh_ = false;
  return *this;
}

void ModelCatalogue::invalidate() {
  std::lock_guard lock(mutex_);
  fresh_ = false;
}

std::vector<ModelInfo> ModelCatalogue::list() {
  std::lock_guard lock(mutex_);
  const auto now = std::chrono::steady_clock::now();
  if (fresh_ && (now - refreshed_at_) < ttl_) {
    return cached_;
  }
  if (http_ == nullptr) {
    return ModelRegistry::with_defaults().list();
  }
  auto fetched = fetch_openrouter_models(*http_, api_key_, timeout_);
  if (fetched && !fetched->empty()) {
    cached_ = std::move(*fetched);
    refreshed_at_ = now;
    fresh_ = true;
    return cached_;
  }
  if (fresh_) {
    return cached_;  // Keep the last good list across a transient failure.
  }
  return ModelRegistry::with_defaults().list();
}

}  // namespace freecoder::agent
