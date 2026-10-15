# Architecture

`freecoder` is layered so that the engine core stays independent of transport
and UI, and so third parties can extend it through a narrow, stable interface.

```
            ┌─────────────────────────────────────────────┐
            │                  SDK (sdk/)                 │
            │   Client — wires config + bus + registry     │
            │           + plugin manager                   │
            └───────────────┬─────────────────────────────┘
                            │ owns
      ┌─────────────────────┼───────────────────────────┐
      │                     │                           │
┌─────▼─────┐       ┌───────▼───────┐          ┌────────▼────────┐
│  Config   │       │   EventBus    │          │  ToolRegistry   │
│ (core/)   │       │   (core/)     │          │   (plugin/)     │
└───────────┘       └───────┬───────┘          └────────▲────────┘
                            │ publish/subscribe          │ register
                    ┌───────▼────────────────────────────┴──────┐
                    │            PluginManager (plugin/)          │
                    │  static plugins + dlopen'd shared modules   │
                    └─────────────────────────────────────────────┘
```

## Layers

### `core` — primitives

- **error / result** — `ErrorCode`, `Error`, and `Result<T>` (aliased to
  `std::expected<T, Error>`). All fallible API boundaries return these rather
  than throwing.
- **event / event_bus** — a thread-safe, topic-based pub/sub bus with RAII
  subscriptions and wildcard matching (`session.*`, `*`). Handlers run on the
  publisher's thread; the bus releases its lock before invoking handlers so
  handlers may publish or subscribe re-entrantly.
- **config** — layered configuration merged from defaults, project and user
  JSON/JSONC files, and `FREECODER__…` environment variables. Access is typed
  through dotted paths (`server.port`).
- **log** — a thin facade over spdlog so the backend can be swapped without
  touching call sites.

### `plugin` — extension surface

- **tool** — `ITool` is the polymorphic unit of work. `ToolDescriptor` describes
  it (id, schemas, capabilities) and `ToolContext` supplies ambient services at
  invocation time. `make_tool()` adapts a `std::function` into an `ITool`.
- **registry** — a thread-safe `ToolRegistry` keyed by tool id.
- **plugin / context** — `IPlugin` with `initialize(PluginContext&)` /
  `shutdown()`. `PluginContext` hands a plugin the registry, bus, and config.
- **manager** — discovers plugins, resolves dependency order (topological sort
  with cycle detection), initializes them, and tears them down in reverse. It
  tracks which tools each plugin registered and removes them **before**
  `dlclose`, because a tool object's destructor lives in the plugin image.
- **abi.h** — the C ABI for dynamic plugins. A module exports one symbol,
  `freecoder_plugin_entry`, returning a descriptor table gated by
  `FREECODER_PLUGIN_ABI_VERSION`.

### `sdk` — embedding surface

`Client` owns the config, event bus, tool registry and plugin manager, and
exposes a small stable API: `create`, `start`, `stop`, `call_tool`, plus
accessors. It is non-copyable and non-movable so that the plugin manager's
references remain valid for its lifetime. `run_agent()` wires a model provider
to the client's tools and persists the transcript to a session store.

### `agent` — runtime (Phase 1)

- **async core** (`core/`): a `Scheduler` thread pool, `Future`/`Promise` with
  timeouts, and a `CancellationToken` shared between sources and tokens.
- **message / model** — `Message`/`Part` (text, tool call, tool result) with
  JSON round-tripping, and a `ModelProvider` interface with a `ScriptedModel`
  for tests and local development.
- **providers / transport** — `OpenAICompatibleProvider` speaks the OpenAI
  chat-completions schema (llama.cpp's `llama-server`, OpenRouter, OpenAI) and
  `AnthropicProvider` speaks the Anthropic Messages API, both over a pluggable
  `HttpClient` (a libcurl implementation is provided). They support SSE
  streaming (deltas published as `model.delta`), sanitize tool names to the
  provider character set, and map HTTP errors to `ErrorCode`s.
- **registry / routing** — `ModelRegistry` holds capability and pricing metadata
  and produces fallback chains; `FallbackProvider` retries across providers on
  retryable errors. `ProviderFactory` (`make_provider*`) builds providers from a
  resolved `ProviderSpec`.
- **local model** — `LlamaCppProvider` discovers libllama at runtime for future
  in-process inference; absent it, callers are directed to `llama-server`.
- **agent** — the loop: Planning → `ModelProvider::generate` → Acting (invoke
  tools) → Observing → repeat, until the model stops requesting tools or the
  step budget is exhausted. Per-step and per-tool timeouts are enforced by
  running calls on the scheduler. `estimate_tokens` / `truncate_messages`
  provide context-window accounting.
- **session** — SQLite-backed persistence of sessions, messages, and the event
  log, with an in-memory fallback when built without SQLite.

### `server` — transports (Phase 3)

- **http** — a dependency-free HTTP/1.1 server (POSIX sockets) with a small
  router (method + `:param` patterns), `Content-Length` bodies, and streaming
  responses for server-sent events. Shutdown cancels a shared token so
  long-lived SSE handlers unblock.
- **api** — builds the REST router (`/health`, `/v1/tools`, `/v1/models`,
  `/v1/tools/:id/invoke`, `/v1/sessions`, `/v1/agent/run`, `/v1/events`) from an
  `ApiContext` (client + optional model provider).
- **client** — `server::Client` speaks the same API over any
  `agent::HttpClient`, powering the CLI's `--server` mode.

### `mcp` — Model Context Protocol (Phase 3)

- **transport** — `StdioTransport` (spawns a server, newline-delimited JSON-RPC)
  and `HttpTransport` (Streamable HTTP, one request per POST).
- **client** — `initialize` handshake, `tools/list`, `tools/call`.
- **bridge** — `register_tools` wraps each MCP tool as an `ITool` in the
  registry; the `McpClient` must outlive the registrations.

### `tui` — terminal surface (Phase 3)

- **keys / line_editor / render** — pure, unit-tested logic: escape-sequence
  decoding, a cursor-aware line editor with history, and a fixed-size frame
  renderer (`TuiView` → `Frame`).
- **terminal** — POSIX raw mode, size query, key reads and ANSI drawing
  (alternate screen buffer, restored on exit).
- **app / backends** — the input loop with streaming output, backed by either
  the in-process SDK (`make_local_backend`) or a remote server
  (`make_remote_backend`).

## Key invariants

1. **Result over exceptions** on public boundaries.
2. **Tool lifetime ⊆ plugin library lifetime.** `PluginManager::shutdown_all`
   removes a plugin's tools before unloading its library.
3. **Handler re-entrancy.** `EventBus::publish` never holds its lock while
   invoking user handlers.
4. **Layered config precedence** is documented and tested.

## What is not here yet

The runtime is a skeleton. The agent loop, session store, model/provider
abstraction, MCP integration, and network transports are future phases — see
[`PORT_PLAN.md`](PORT_PLAN.md).
