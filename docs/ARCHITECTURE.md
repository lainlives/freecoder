# Architecture

This document describes how the freecoder codebase is organized and how the
major subsystems interact. It is intended for contributors and embedders who
need to understand the internal structure.

## High-level component diagram

```
┌─────────────────────────────────────────────────────────────────────┐
│                            SDK / CLI                                 │
│                         (freecoder::sdk::Client)                    │
└─────────────────────────────────────────────────────────────────────┘
                                    │ owns
                                    ▼
┌─────────────────────────────────────────────────────────────────────┐
│                         Core Services                               │
│  ┌─────────────┐  ┌─────────────┐  ┌─────────────┐  ┌───────────┐ │
│  │   Config    │  │  Event Bus  │  │  Scheduler  │  │  Logging  │ │
│  │  (layered)  │  │  (pub/sub)  │  │ (threadpool)│  │ (spdlog)  │ │
│  └─────────────┘  └─────────────┘  └─────────────┘  └───────────┘ │
└─────────────────────────────────────────────────────────────────────┘
         │               │               │               │
         ▼               ▼               ▼               ▼
┌─────────────────────────────────────────────────────────────────────┐
│                       Plugin Manager                                │
│  (discovers .freecoder.plugin manifests, dlopen, dependency order) │
└─────────────────────────────────────────────────────────────────────┘
         │
         ▼
┌─────────────────────────────────────────────────────────────────────┐
│                      Tool Registry                                  │
│           (thread-safe, maps tool_id → ITool instance)              │
└─────────────────────────────────────────────────────────────────────┘
         │
         ▼
┌─────────────────────────────────────────────────────────────────────┐
│                         Agent Runtime                               │
│  ┌─────────────────┐  ┌─────────────────┐  ┌─────────────────────┐ │
│  │  Agent Loop     │  │  Model Provider │  │  Session Store      │ │
│  │  (state machine)│  │  (OpenAI/Anthr) │  │  (SQLite)           │ │
│  └─────────────────┘  └─────────────────┘  └─────────────────────┘ │
└─────────────────────────────────────────────────────────────────────┘
         │
         ▼
┌─────────────────────────────────────────────────────────────────────┐
│                         Transports                                  │
│  ┌─────────────┐  ┌─────────────┐  ┌─────────────┐  ┌───────────┐ │
│  │ HTTP Server │  │   TUI       │  │  MCP Client │  │  GitHub   │ │
│  │  (REST API) │  │  (local/    │  │  (stdio/    │  │  (device  │ │
│  │             │  │   remote)   │  │   HTTP)     │  │   flow)   │ │
│  └─────────────┘  └─────────────┘  └─────────────┘  └───────────┘ │
└─────────────────────────────────────────────────────────────────────┘
```

## Module overview

| Area | Headers | Responsibility |
|------|---------|----------------|
| Errors/results | `core/error.hpp`, `core/result.hpp` | `ErrorCode`, `Error`, `Result<T>`, `Status` |
| Events | `core/event.hpp`, `core/event_bus.hpp` | pub/sub bus, `Event`, `Subscription` |
| Config | `core/config.hpp` | layered JSON/JSONC + env config |
| Logging | `core/log.hpp` | spdlog facade |
| Async | `core/scheduler.hpp`, `core/future.hpp`, `core/cancellation.hpp` | thread pool, futures, cancellation |
| Agent | `agent/agent.hpp`, `agent/model.hpp`, `agent/message.hpp` | agent loop, providers, messages |
| Providers | `agent/openai_compat.hpp`, `agent/anthropic.hpp`, `agent/transport.hpp` | OpenAI-compatible + Anthropic + HTTP transport |
| Registry/router | `agent/registry.hpp`, `agent/provider.hpp` | model metadata, fallbacks, provider factory |
| Server | `server/http.hpp`, `server/api.hpp`, `server/client.hpp` | HTTP server, REST API, client |
| MCP | `mcp/transport.hpp`, `mcp/client.hpp`, `mcp/bridge.hpp` | MCP client + tool bridge |
| GitHub | `github/github.hpp`, `github/tools.hpp` | App device-flow auth + REST tools |
| TUI | `tui/app.hpp`, `tui/render.hpp`, `tui/terminal.hpp`, `tui/backends.hpp` | terminal UI (local/remote) |
| Sessions | `agent/session.hpp` | SQLite persistence + event log |
| Tools | `plugin/tool.hpp` | `ITool`, `ToolDescriptor`, `ToolContext` |
| Plugins | `plugin/plugin.hpp`, `plugin/context.hpp` | `IPlugin`, lifecycle metadata |
| Registry | `plugin/registry.hpp` | thread-safe `ToolRegistry` |
| Manager | `plugin/manager.hpp` | discovery, dependency order, dlopen |
| ABI | `plugin/abi.h` | stable C ABI for dynamic plugins |
| SDK | `sdk/client.hpp` | `Client`: wires everything together |

## Ownership model

The `Client` (in `sdk/client.hpp`) is the root object. It owns:

1. `Config` — merged from defaults, project file, user file, environment.
2. `EventBus` — global pub/sub for agent events, tool calls, logs.
3. `Scheduler` — fixed-size thread pool for async work.
4. `ToolRegistry` — thread-safe map `tool_id → ITool`.
5. `PluginManager` — discovers and loads dynamic plugins.
6. `Agent` — the conversational loop (if started).
7. `SessionStore` — SQLite-backed session persistence (optional).

**Plugin lifetime:** Tools registered by a plugin are removed **before** its
library is `dlclose`d (see `PluginManager::shutdown_all`). The `Client`
destructor performs this ordering automatically.

## Event bus

`EventBus` is a lock-free-ish pub/sub (single-writer, multi-reader).
Components subscribe to event types (e.g. `ToolCall`, `AgentStep`, `LogMessage`)
and receive callbacks on the scheduler's threads. The bus is also exposed over
the HTTP API (`GET /v1/events`) and the TUI for live inspection.

## Agent loop

`Agent::run()` implements a turn-based state machine:

1. **Prompt** → build messages from session history + current prompt, with any
   pinned messages inserted before the latest user turn.
2. **Call provider** → stream response via SSE or blocking.
3. **Handle tool calls** → for each tool call:
   - Look up tool in `ToolRegistry`.
   - Execute with `ToolContext` (bus, config, cancellation token).
   - Feed result back into the conversation.
4. **Persist** → append the turn to `SessionStore`.
5. **Repeat** until the model finishes or the step budget is exhausted.

Cancellation flows through `CancellationToken` from the CLI/TUI/server down to
individual tool executions and provider streams.

## Session persistence

`SessionStore` uses SQLite (`~/.freecoder/sessions.db` by default). Each session
stores:
- `id` (UUID), `created_at`, `updated_at`
- JSON array of `Message` objects (user/assistant/tool)
- JSON metadata, including `pinned_messages` injected into requests
- Context window accounting (token counts per message)

When `persist_sessions` is `false` or SQLite is unavailable, sessions live in
memory only.

## Plugin system

Dynamic plugins are shared libraries exporting `freecoder_plugin_entry` (see
`plugin/abi.h`). The manager:

1. Scans `plugin.directory` for `.freecoder.plugin` JSON manifests.
2. Validates ABI version and capability policy.
3. Resolves dependencies topologically (Kahn's algorithm).
4. `dlopen`s each library in dependency order.
5. Calls the entry point → plugin registers tools via `ToolRegistry::add`.
6. On shutdown, tools are unregistered **before** `dlclose`.

Built-in tools (in `src/plugin/builtin_tools.cpp`) are registered directly at
startup and do not require a plugin.

## HTTP server

`server::HttpServer` is a tiny, dependency-free HTTP/1.1 server (built on
libcurl's multi interface when available, or a custom epoll/kqueue loop).
It exposes:

- `GET  /v1/tools` — list tools
- `POST /v1/tools/:id/call` — invoke a tool
- `GET  /v1/sessions` — list sessions
- `POST /v1/sessions` — create session
- `GET  /v1/sessions/:id` — get session
- `GET  /v1/events` — Server-Sent Events stream
- `POST /v1/agent/run` — start agent turn

Bearer-token auth is optional (`server.auth.token`).

## TUI

The TUI (`tui/`) has two backends:

- **Local** — drives the agent directly via `Client`.
- **Remote** — connects to a running `freecoder serve` instance over HTTP + SSE.

Both share the same rendering logic (`render.hpp`). The TUI supports:
- Chat view with streaming responses
- Tool call panel (live status, duration)
- Session browser (`/sessions` command)
- Pinned-context view (`/pinned` command)
- Double-Escape cancellation of in-flight work

## MCP client

`mcp::Client` implements the Model Context Protocol (stdio and Streamable HTTP
transports). It:

1. Launches/connects to an MCP server.
2. Performs initialization handshake.
3. Lists tools via `tools/list`.
4. Bridges each MCP tool into freecoder's `ToolRegistry` with a `mcp.<name>`
   prefix.
5. Forwards tool calls back to the MCP server.

## GitHub integration

`github::GitHubClient` implements OAuth device flow for GitHub Apps. It exposes
~50 REST endpoints as freecoder tools (`github.repo.*`, `github.issue.*`,
`github.pull.*`, `github.workflow.*`, `github.search.*`, etc.). The token is
cached to `~/.config/freecoder/github-token.json` (mode 0600).

## Configuration layering

`Config` merges four layers (later wins):

1. Built-in defaults (`Config::defaults()`)
2. Project file: `freecoder.json` or `freecoder.jsonc` at `project_root`
3. User file: `$XDG_CONFIG_HOME/freecoder/config.json[c]` or `~/.config/freecoder/...`
4. Environment: `FREECODER__SECTION__KEY=value` (double-underscore separator)

All values are JSON; JSONC (comments, trailing commas) is accepted in files.

## Error handling

API boundaries use `freecoder::core::Result<T>` (based on `std::expected`) or
`Status`. Exceptions are **not** thrown across public API boundaries. Internally,
components may use exceptions but must catch and convert at module edges.

## Threading

- `Scheduler` owns a fixed thread pool (configurable, default = CPU count).
- `EventBus` dispatches on scheduler threads.
- `ToolRegistry` is thread-safe (mutex-protected).
- `SessionStore` uses SQLite serialized mode; calls are scheduled on the pool.
- The TUI runs the event loop on the main thread; agent work runs on the pool.
- Cancellation tokens are thread-safe and can be signaled from any thread.

## Build structure

```
freecoder_core      (core/, agent/, plugin/, github/, mcp/, server/, session/)
freecoder_cli       (cli/main.cpp)
freecoder_sdk       (sdk/client.cpp)
freecoder_plugin_echo    (plugins/echo/)
freecoder_plugin_filetools (plugins/filetools/)
freecoder_tests     (tests/*.cpp)
```

All targets are defined in `src/CMakeLists.txt` and `plugins/*/CMakeLists.txt`.
The SDK (`freecoder_sdk`) is the recommended embedding surface; it re-exports
only public headers from `include/freecoder/`.