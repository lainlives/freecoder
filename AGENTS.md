# AGENTS.md — freecoder

Guidance for automated agents and contributors working in this repository.

## What this project is

`freecoder` is a **C++ agent runtime and plugin platform**, an independent
reimplementation of the ideas behind opencode. It is **not** affiliated with
opencode. Never introduce the opencode name into code, config, install paths, or
branding — the project deliberately uses `freecoder` everywhere.

## Ground rules

- Read existing code before changing it; match the established style.
- Keep changes small and scoped. Do not add dependencies without asking.
- Never hardcode secrets, API keys, or credentials.
- Never `git push --force`.
- You may commit and push this project without asking first; see Git below.

## Build

Requires CMake 3.20+, a C++23 compiler, Ninja, and the dev packages for
`nlohmann_json`, `fmt`, `spdlog`, and `GTest` (OpenSSL/libcurl/SQLite3 optional).

```bash
scripts/build.sh                 # configure + build the debug preset
cmake --preset debug             # or drive CMake directly (compile_commands in build/)
cmake --build build --parallel
```

Presets: `debug` (default), `release`, `asan`. Binaries: `build/out/bin`.

## Test

```bash
scripts/test.sh                                        # build + ctest
ctest --test-dir build --output-on-failure             # tests only
```

All tests must pass before a change is considered complete.

## Format & lint

```bash
scripts/format.sh            # clang-format -i over include/ src/ tests/ plugins/
clang-tidy -p build <file>   # per-file static analysis (config in .clang-tidy)
```

The warning policy lives in `cmake/CompilerWarnings.cmake`. CI builds should set
`-DFREECODER_WARNINGS_AS_ERRORS=ON`.

## Code conventions

- **C++23**, standard library first. No new third-party dependency without sign-off.
- 2-space indentation, 100-column limit (see `.clang-format`).
- `snake_case` functions/variables, `CamelCase` types, private members suffixed `_`.
- Prefer `std::expected`-based `freecoder::core::Result<T>` / `Status` over
  exceptions on API boundaries.
- `[[nodiscard]]` on fallible or pure functions.
- Public headers live under `include/freecoder/` and are the stable API surface.
  Do not expose implementation details from them.

## Architecture at a glance

| Area            | Header(s)                          | Responsibility                       |
| --------------- | ---------------------------------- | ------------------------------------ |
| Errors/results  | `core/error.hpp`, `core/result.hpp`| `ErrorCode`, `Error`, `Result`       |
| Events          | `core/event.hpp`, `core/event_bus.hpp` | pub/sub bus, `Event`, `Subscription` |
| Config          | `core/config.hpp`                  | layered JSON/JSONC + env config      |
| Logging         | `core/log.hpp`                     | spdlog facade                        |
| Async           | `core/scheduler.hpp`, `core/future.hpp`, `core/cancellation.hpp` | thread pool, futures, cancellation |
| Agent           | `agent/agent.hpp`, `agent/model.hpp`, `agent/message.hpp` | agent loop, providers, messages |
| Providers       | `agent/openai_compat.hpp`, `agent/anthropic.hpp`, `agent/transport.hpp` | OpenAI-compatible + Anthropic + HTTP transport |
| Registry/router | `agent/registry.hpp`, `agent/provider.hpp` | model metadata, fallbacks, provider factory |
| Server          | `server/http.hpp`, `server/api.hpp`, `server/client.hpp` | HTTP server, REST API, client |
| MCP             | `mcp/transport.hpp`, `mcp/client.hpp`, `mcp/bridge.hpp` | MCP client + tool bridge |
| GitHub          | `github/github.hpp`, `github/tools.hpp` | App device-flow auth + REST tools |
| TUI             | `tui/app.hpp`, `tui/render.hpp`, `tui/terminal.hpp`, `tui/backends.hpp` | terminal UI (local/remote) |
| Sessions        | `agent/session.hpp`                | SQLite persistence + event log       |
| Tools           | `plugin/tool.hpp`                  | `ITool`, `ToolDescriptor`, `ToolContext` |
| Plugins         | `plugin/plugin.hpp`, `plugin/context.hpp` | `IPlugin`, lifecycle metadata  |
| Registry        | `plugin/registry.hpp`              | thread-safe `ToolRegistry`           |
| Manager         | `plugin/manager.hpp`               | discovery, dependency order, dlopen  |
| ABI             | `plugin/abi.h`                     | stable C ABI for dynamic plugins     |
| SDK             | `sdk/client.hpp`                   | `Client`: wires everything together  |

Ownership: the `Client` owns config, bus, registry and the plugin manager.
Tools registered by a plugin are removed **before** its library is `dlclose`d
(see `PluginManager::shutdown_all`) — preserve this ordering.

## Adding a tool

1. Build a `ToolDescriptor` (unique dotted `id`, JSON `input_schema`).
2. Provide an implementation — either `make_tool(desc, callable)` or an `ITool`.
3. Register it via `ToolRegistry::add` during `IPlugin::initialize`.
4. Do not retain pointers to bus/config beyond the documented lifetimes.

## Git

Standing permission is granted to **commit and push** this project without
asking first. Rules:

- Commit small, focused changes with Conventional Commit subjects (see below).
- You determine when a change is ready to commit; run the build and tests first.
- Push to `origin` on the current branch. If the branch has diverged, rebase on
  `origin` first — never discard remote work.
- Never `git push --force` or otherwise rewrite published history.
- Do not commit secrets, credentials, or build artifacts (including the dirty
  working tree of the `llama.cpp` submodule).

## Commit style

Conventional Commits: `feat:`, `fix:`, `docs:`, `test:`, `build:`, `refactor:`,
`chore:`. Small, focused commits with a clear subject line.

## Roadmap

The multi-phase plan lives in [`docs/PORT_PLAN.md`](docs/PORT_PLAN.md). Phases 0
(build system, core primitives, plugin API, SDK façade, tests), 1 (async runtime,
agent loop, session store), 2 (model providers: OpenAI-compatible, Anthropic,
registry/fallbacks, and the in-process llama.cpp provider) and 3 (HTTP server +
client/server mode + auth + MCP client + TUI) are complete. Phase 4 (plugin
ecosystem) is in progress: `.freecoder.plugin` manifests, the C++ authoring SDK
(`plugin/sdk.hpp`), capability policy and the first-party `filetools` pack are
done; the Python/Go/Rust SDKs, out-of-process sandboxing and more tool packs
remain, along with a full server IDE.
