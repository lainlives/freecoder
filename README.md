# freecoder

**A C++ agent runtime and plugin platform.**

`freecoder` is an independent, from-scratch C++ reimplementation of the ideas
behind the [opencode](https://github.com/anomalyco/opencode) AI coding agent: a
small, extensible core that discovers tools, loads plugins, and coordinates
agent work over an event bus.

> **Not affiliated with opencode.** `freecoder` is a separate project built for
> the C++ ecosystem. It shares no code, branding, or governance with the
> opencode project, and it uses its own name specifically to avoid confusion.

---

## Why another agent runtime?

The original agent tooling ecosystem is overwhelmingly JavaScript/TypeScript.
`freecoder` exists to provide a **native, embeddable, memory-safe** runtime for
teams that want:

- A **C++ core** with deterministic resource management (RAII, no GC pauses).
- A **stable plugin ABI** so tools can be shipped as independent shared
  libraries and loaded/sandboxed at runtime.
- **Language SDKs** (Python/Go/Rust) layered on one canonical client object.
- **Performance** suitable for long-running, high-concurrency agent workloads.

## Status

**Early framework (v0.1.0).** Phases 0 and 1 of the
[port plan](docs/PORT_PLAN.md) are complete:

- **Phase 0** — build system, core primitives, plugin API, SDK façade, example
  plugin, passing test suite.
- **Phase 1** — async runtime (scheduler, futures, cancellation), the agent
  loop (state machine, step budget, per-step/tool timeouts, tool-call feedback),
  a message/model-provider abstraction, and a SQLite-backed session store with
  context-window accounting.

A model-and-tool conversation runs end-to-end. **Phase 2** (providers) and
**Phase 3** (transports) are complete:

- Providers for OpenAI-compatible endpoints (llama.cpp's `llama-server`,
  OpenRouter, OpenAI) and the Anthropic Messages API, with SSE streaming and a
  model registry with automatic fallbacks — see
  [`docs/PROVIDERS.md`](docs/PROVIDERS.md).
- A dependency-free HTTP server with a REST API, optional bearer-token auth, and
  **client mode** so many CLIs share one engine — see
  [`docs/SERVER.md`](docs/SERVER.md).
- An **MCP client** (stdio + Streamable HTTP) that bridges MCP servers' tools
  into freecoder — see [`docs/MCP.md`](docs/MCP.md).

## Layout

```
include/freecoder/       Public headers (the stable API surface)
  core/                  error, result, event, event_bus, config, log
  plugin/                tool, plugin, registry, manager, abi.h
  sdk/                   client (high-level embedding surface)
src/                     Implementations + CLI
  core/ plugin/ sdk/ cli/
plugins/echo/            Example dynamically loadable plugin
tests/                   GoogleTest unit tests
cmake/                   Build modules (options, warnings, sanitizers, deps)
docs/                    Architecture, plugin guide, port plan
scripts/                 build.sh, test.sh, format.sh
```

## Building

### Requirements

- CMake **3.20+**
- A C++23 compiler (tested with GCC 16 / Clang 22)
- Ninja (recommended)
- Libraries: `nlohmann_json`, `fmt`, `spdlog`, `GTest` (required);
  `OpenSSL`, `libcurl`, `SQLite3` (optional, auto-detected)

```bash
# Configure + build the default Debug preset
scripts/build.sh

# or explicitly
cmake --preset debug
cmake --build build --parallel
```

Binaries land in `build/out/bin`, libraries in `build/out/lib`.

### Presets

| Preset    | Build type | Notes                       |
| --------- | ---------- | --------------------------- |
| `debug`   | Debug      | Tests enabled (default)     |
| `release` | Release    | Link-time optimization      |
| `asan`    | Debug      | AddressSanitizer + UBSan    |

```bash
cmake --preset release && cmake --build build/release
cmake --preset asan    && ctest --test-dir build/asan --output-on-failure
```

### Optional build flags

Configure with `-D<OPTION>=ON|OFF`:

| Option                        | Default | Purpose                        |
| ----------------------------- | ------- | ------------------------------ |
| `FREECODER_BUILD_TESTS`       | ON      | Build the test suite           |
| `FREECODER_BUILD_CLI`         | ON      | Build the `freecoder` CLI      |
| `FREECODER_BUILD_PLUGINS`     | ON      | Build example plugins          |
| `FREECODER_WARNINGS_AS_ERRORS`| OFF     | Promote warnings to errors     |
| `FREECODER_ENABLE_ASAN`       | OFF     | AddressSanitizer               |
| `FREECODER_ENABLE_UBSAN`      | OFF     | UndefinedBehaviorSanitizer     |
| `FREECODER_ENABLE_LTO`        | OFF     | Link-time optimization         |

## Usage

```bash
# Show version
freecoder --version

# List registered tools
freecoder tools

# Load the example plugin and list its tools too
freecoder --plugin build/out/lib tools

# Invoke a tool
freecoder --plugin build/out/lib call echo.reverse '{"text":"freecoder"}'
# -> { "text": "redoceerf" }

# Run the agent loop with a built-in mock model (no API key required)
freecoder agent "reverse this text"
# -> assistant calls core.echo, receives the result, then finishes

# ...or against a real provider
freecoder --provider llama --endpoint http://127.0.0.1:8080/v1 --model local agent "hi"
freecoder --provider openrouter --model openai/gpt-4o-mini agent "hi"
freecoder --provider anthropic --model claude-3-5-sonnet-latest agent "hi"

# List known models with capability/pricing metadata
freecoder models

# Run a server and connect clients to it
freecoder serve --port 8787 &
freecoder --server http://127.0.0.1:8787 tools
freecoder --server http://127.0.0.1:8787 agent "summarize this"
freecoder --server http://127.0.0.1:8787 events '*'

# Interactive terminal UI (local or against a server)
freecoder tui
freecoder --server http://127.0.0.1:8787 tui

# Multi-turn session (context persists across calls)
freecoder --session-db /tmp/freecoder.db agent "My name is Ada."            # prints session id
freecoder --session-db /tmp/freecoder.db --session <id> agent "What is my name?"

# Start the engine (loads plugins, initializes them)
freecoder --plugin build/out/lib run
```

## Configuration

Configuration is layered; later sources win:

1. Built-in defaults
2. Project file: `<root>/freecoder.json[c]`
3. User file: `~/.config/freecoder/config.json[c]`
4. Environment: `FREECODER__SECTION__KEY=value`

```jsonc
// freecoder.jsonc
{
  "server": { "host": "127.0.0.1", "port": 8080 },
  "plugins": { "directory": "./plugins" }
}
```

```bash
export FREECODER__SERVER__PORT=9090   # overrides the file value
```

## Sessions

Conversations are recorded to SQLite by default at **`~/.freecoder/sessions.db`**
(the directory is created on demand). Sessions persist across runs and can be
resumed with `--session <id>`.

- `freecoder sessions` — list recorded sessions (newest first).
- `/sessions` in the TUI — list sessions; `/sessions <id>` resumes one.
- Pin context with the `pin.message` tools; `/pinned` in the TUI shows what is
  pinned. Pins live in session metadata and are injected before the latest user
  turn on every request.
- `--session-db PATH` — override the database location.
- `--session ID` — continue an existing session.
- Set `"session": { "persist": false }` (or build without SQLite) to keep
  sessions in memory only.

## GitHub integration

An optional GitHub App integration authenticates with the OAuth **device flow**
and exposes the GitHub REST API as tools (repositories, issues, pull requests,
releases, search and Actions workflows/runs). It is disabled by default.

```jsonc
{
  "github": {
    "enabled": true,
    "app_id": 5355785,             // default
    "client_id": "Iv1.xxxxxxxx"
  }
}
```

Enable it, then run the `github.auth.begin` / `github.auth.complete` tools to
authorize once; the token is cached. See [`docs/GITHUB.md`](docs/GITHUB.md) for
the full configuration reference and tool list.

## Embedding (SDK)

```cpp
#include "freecoder/sdk/client.hpp"

auto client = freecoder::sdk::Client::create({
    .project_root = std::filesystem::current_path(),
    .plugin_dir = "build/out/lib",
});
if (!client) { /* handle error */ }

(*client)->start();

auto result = (*client)->call_tool("echo.reverse", {{"text", "hi"}});
if (result) {
  std::cout << result->output.dump() << "\n";
}
```

## Writing a plugin

A dynamic plugin exports a single C ABI symbol, `freecoder_plugin_entry`, and
implements `freecoder::plugin::IPlugin`. See
[`plugins/echo/echo_plugin.cpp`](plugins/echo/echo_plugin.cpp) for a complete
example and [`docs/PLUGIN_API.md`](docs/PLUGIN_API.md) for the guide.

## Testing

```bash
scripts/test.sh          # build + run unit tests
ctest --test-dir build --output-on-failure
```

## Documentation

- [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) — how the pieces fit together
- [`docs/PLUGIN_API.md`](docs/PLUGIN_API.md) — plugin + tool authoring guide
- [`docs/PROVIDERS.md`](docs/PROVIDERS.md) — model providers (llama-server, OpenRouter)
- [`docs/SERVER.md`](docs/SERVER.md) — HTTP server and client/server mode
- [`docs/MCP.md`](docs/MCP.md) — Model Context Protocol servers
- [`docs/GITHUB.md`](docs/GITHUB.md) — GitHub App integration + tools
- [`docs/TUI.md`](docs/TUI.md) — interactive terminal UI
- [`docs/PORT_PLAN.md`](docs/PORT_PLAN.md) — the full multi-phase roadmap

## Contributing

See [`AGENTS.md`](AGENTS.md) for build/test/lint commands and code conventions.

## License

[MIT](LICENSE) © 2026 freecoder contributors.
