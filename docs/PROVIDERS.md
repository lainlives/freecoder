# Model Providers

freecoder supports multiple model providers through a unified abstraction. The
provider system is built around:

- `freecoder::agent::ModelProvider` — abstract interface
- `freecoder::agent::ModelRegistry` — metadata, fallbacks, factory

## Provider types

### OpenAI-compatible (`openai_compat`)

Works with any endpoint implementing the OpenAI Chat Completions API:
- **llama.cpp** `llama-server`
- **OpenRouter** (`https://openrouter.ai/api/v1`)
- **OpenAI** (`https://api.openai.com/v1`)
- **LocalAI**, **vLLM**, **TGI**, etc.

Configuration:
```jsonc
{
  "provider": {
    "type": "openai_compat",
    "endpoint": "http://127.0.0.1:8080/v1",
    "api_key": "sk-...",          // optional for local endpoints
    "model": "meta-llama/llama-3.1-8b-instruct",
    "stream": true,
    "timeout_seconds": 60
  }
}
```

### Anthropic (`anthropic`)

Implements the Anthropic Messages API (Claude models).

Configuration:
```jsonc
{
  "provider": {
    "type": "anthropic",
    "endpoint": "https://api.anthropic.com",
    "api_key": "sk-ant-...",
    "model": "claude-3-5-sonnet-latest",
    "stream": true,
    "timeout_seconds": 60
  }
}
```

### Mock (`mock`)

Built-in provider that echoes the last user message (for testing without API keys).
Enabled by default when no provider is configured.

## Model registry

`ModelRegistry` holds metadata for known models:

```cpp
struct ModelInfo {
    std::string id;              // e.g. "openai/gpt-4o-mini"
    std::string display_name;
    std::string provider_type;   // "openai_compat", "anthropic"
    std::vector<std::string> capabilities; // "tools", "vision", "streaming"
    int context_window = 0;
    int max_output_tokens = 0;
    double pricing_prompt = 0.0; // $/1M tokens
    double pricing_completion = 0.0;
};
```

The registry is populated from:
1. Built-in defaults (common OpenRouter/Anthropic models)
2. User config: `models` array in `freecoder.jsonc`
3. Provider-specific discovery (e.g. `GET /models` from llama-server)

CLI:
```bash
# List all registered models with metadata
freecoder models

# Filter by capability
freecoder models --capability tools
```

## Automatic fallbacks

When a provider request fails (timeout, 5xx, rate limit), the agent can
automatically retry with the next model in the fallback chain.

Configuration:
```jsonc
{
  "provider": {
    "type": "openai_compat",
    "endpoint": "https://openrouter.ai/api/v1",
    "model": "openai/gpt-4o",
    "fallbacks": [
      "openai/gpt-4o-mini",
      "anthropic/claude-3.5-haiku"
    ]
  }
}
```

Or globally:
```jsonc
{
  "model_fallbacks": {
    "openai/gpt-4o": ["openai/gpt-4o-mini", "meta-llama/llama-3.1-70b-instruct"],
    "anthropic/claude-3-5-sonnet-latest": ["anthropic/claude-3.5-haiku"]
  }
}
```

The CLI `--model` flag also accepts a comma-separated list:
```bash
freecoder --model openai/gpt-4o,openai/gpt-4o-mini agent "hi"
```

## Provider factory

`ProviderFactory::create(const ProviderConfig&)` constructs the appropriate
`ModelProvider` implementation. It is used by:
- The CLI (`--provider`, `--endpoint`, `--model`)
- The SDK (`Client::create_with_provider()`)
- The HTTP server (per-request provider override)

## Streaming

All providers support SSE streaming (`stream: true`). The agent consumes the
stream incrementally, yielding partial tool calls and text to the event bus and
TUI in real time.

## Timeout and retry

Per-request timeouts are enforced by the HTTP transport (`agent/transport.hpp`).
Default: 60 seconds. Configure with `timeout_seconds`.

Retries are handled at the agent loop level (see `Agent::run()`); the provider
itself does not retry automatically (except for the fallback chain).

## Adding a custom provider

1. Implement `ModelProvider` in `agent/model.hpp`.
2. Register it in `ProviderFactory::create()` (or extend the factory).
3. Add model metadata to the registry for fallback support.

See `src/agent/openai_compat.cpp` and `src/agent/anthropic.cpp` for reference
implementations.

## CLI reference

| Flag | Description |
|------|-------------|
| `--provider TYPE` | `openai_compat`, `anthropic`, `mock` |
| `--endpoint URL` | Provider base URL |
| `--model ID` | Model identifier (comma-separated for fallbacks) |
| `--api-key KEY` | API key (or `FREECODER_API_KEY` env) |
| `--stream` / `--no-stream` | Enable/disable SSE streaming |

## Environment variables

| Variable | Purpose |
|----------|---------|
| `FREECODER_PROVIDER_TYPE` | Provider type |
| `FREECODER_PROVIDER_ENDPOINT` | Base URL |
| `FREECODER_PROVIDER_MODEL` | Model ID |
| `FREECODER_API_KEY` | API key for any provider |
| `FREECODER_ANTHROPIC_API_KEY` | Anthropic-specific key |