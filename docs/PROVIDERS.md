# Model Providers

`freecoder` talks to models through the `ModelProvider` interface
(`freecoder/agent/model.hpp`). The first shipping implementation,
`OpenAICompatibleProvider`, speaks the OpenAI chat-completions schema, which
covers **llama.cpp's `llama-server`**, **OpenRouter**, **OpenAI**, and any other
compatible server.

## Selecting a provider

Via CLI flags (they apply to the `agent` command):

```bash
# Local llama.cpp server (no API key)
freecoder --provider llama --endpoint http://127.0.0.1:8080/v1 \
          --model my-model agent "Summarize this repo"

# OpenRouter
freecoder --provider openrouter --model openai/gpt-4o-mini \
          agent "Write a haiku about C++"

# Any OpenAI-compatible endpoint
freecoder --provider openai --endpoint https://api.example.com/v1 \
          --api-key "$KEY" --model some-model agent "hello"
```

Via environment variables:

```bash
export FREECODER_PROVIDER=openrouter
export FREECODER_MODEL=openai/gpt-4o-mini
export OPENROUTER_API_KEY=sk-or-...
freecoder agent "hello"
```

Via configuration (`freecoder.jsonc`), which the CLI reads when no flags are
given:

```jsonc
{
  "model": {
    "provider": "openrouter",
    "name": "anthropic/claude-3.5-sonnet",
    "api_key": "sk-or-...",
    "temperature": 0.2,
    "max_tokens": 1024,
    "stream": true
  }
}
```

Precedence: CLI flag → environment variable → config file.

## llama.cpp (`llama-server`)

Start a server exposing the OpenAI-compatible API:

```bash
llama-server -m model.gguf --port 8080 --jinja
```

Then point freecoder at it (no key needed):

```bash
freecoder --provider llama --model local agent "reverse the word 'freecoder'"
```

`--jinja` enables the model's chat template and tool-calling support, which
`freecoder` relies on for tool calls.

## OpenRouter

Get a key at <https://openrouter.ai/keys>:

```bash
export OPENROUTER_API_KEY=sk-or-...
freecoder --provider openrouter --model openai/gpt-4o-mini agent "hello"
```

The provider sends `Authorization: Bearer <key>` plus the recommended
attribution headers `HTTP-Referer` and `X-Title`. Streaming is enabled by
default.

## Anthropic

The native Messages API is supported directly (not via a compatibility shim):

```bash
export ANTHROPIC_API_KEY=sk-ant-...
freecoder --provider anthropic --model claude-3-5-sonnet-latest agent "hello"
```

Requests are sent to `POST https://api.anthropic.com/v1/messages` with the
`x-api-key` and `anthropic-version` headers. System messages are hoisted into the
top-level `system` field, tool results are emitted as `tool_result` content
blocks inside a user turn (consecutive results are merged), and streaming uses
the Messages SSE event stream (`content_block_delta`, `message_delta`, …).

## Model registry and fallbacks

`ModelRegistry::with_defaults()` ships a small catalogue of well-known models
with capability and indicative pricing metadata. List it with:

```bash
freecoder models
```

### Live OpenRouter catalogue

`--live` pulls the current catalogue straight from OpenRouter's public
`GET https://openrouter.ai/api/v1/models` endpoint and prints it instead of the
built-in list:

```bash
freecoder models --live
```

This is **opt-in** rather than done at start-up: the request adds network
latency, so it is deliberately confined to the `models` command (and uses a
short timeout, falling back to the built-in registry with a warning on failure).
Prices are converted from USD-per-token to USD-per-million, and models that
cannot emit text are filtered out. When `OPENROUTER_API_KEY` is set it is sent as
a bearer token; the endpoint itself needs no authentication.

A running server exposes the same catalogue at `GET /v1/models`, refreshed at
most once every five minutes and cached between requests (see
[SERVER.md](SERVER.md)); disable it with `server.live_models = false`.

When a remote provider fails with a *retryable* error (`Unavailable`, `Timeout`,
`ResourceExhausted`, `Internal`), `FallbackProvider` retries the request against
the next same-provider model from the registry's fallback chain and publishes a
`provider.fallback` event. Disable this with `--no-fallback`.

## Embedding

```cpp
#include "freecoder/agent/openai_compat.hpp"
#include "freecoder/agent/transport.hpp"

using namespace freecoder::agent;

CurlHttpClient http;
auto config = openrouter_config(std::getenv("OPENROUTER_API_KEY"),
                                "openai/gpt-4o-mini");
OpenAICompatibleProvider provider(config, http, client.bus_ptr());

Agent agent(AgentDependencies{.model = &provider, .tools = &client.tools(),
                              .config = &client.config(), .bus = client.bus_ptr()});
auto run = agent.run({Message::text_message(Role::User, "hello")}, {});
```

## Wire format notes

- **Tool names** are sanitized to `[a-zA-Z0-9_-]` (max 64 chars) because OpenAI
  and some compatible servers reject dotted ids. The provider maps sanitized
  names back to original tool ids when parsing responses, so `core.echo` is sent
  as `core_echo` and resolved back to `core.echo`.
- **Streaming** uses SSE (`data: {…}` lines, terminated by `data: [DONE]`, with
  `:` comment lines skipped). Text deltas are published on the event bus as
  `model.delta`.
- **Errors**: a non-2xx response is surfaced as an `Error` whose code is derived
  from the status (401/403 → `Unauthenticated`, 429 → `ResourceExhausted`,
  5xx → `Unavailable`), with the provider's `error.message` preserved.

## Configuration keys

| Key                  | Meaning                                   |
| -------------------- | ----------------------------------------- |
| `model.provider`     | `openrouter`, `llama`, `openai`, …        |
| `model.name`         | Model id (alias: `model.model`)           |
| `model.base_url`     | Override the endpoint base URL            |
| `model.api_key`      | API key                                   |
| `model.temperature`  | Sampling temperature                      |
| `model.top_p`        | Nucleus sampling                          |
| `model.max_tokens`   | Max completion tokens                     |
| `model.stream`       | Enable SSE streaming                      |
| `model.timeout_ms`   | Request timeout in milliseconds           |
| `model.headers`      | Extra request headers (object)            |

Environment overrides use the `FREECODER__MODEL__*` form, e.g.
`FREECODER__MODEL__API_KEY`.
