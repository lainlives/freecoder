# freecoder Port Plan

A phased plan to port the opencode agent architecture to C++ with a plugin API
and SDK. Phases are ordered; some phases overlap.

Status: `[x]` done · `[-]` in progress · `[ ]` not started.

Current: 177 GoogleTest cases green under the `debug` preset.

---

## Phase 0 — Foundation [x]

Goal: a buildable, tested skeleton with the public API defined.

- [x] **0.1 Repository & build system**
  - [x] CMake 3.20+ project with C++23, Ninja presets (`debug`/`release`/`asan`)
  - [x] `cmake/` modules: options, compiler warnings, sanitizers, dependencies
  - [x] Output layout `build/out/{bin,lib}`, generated `version.hpp`
  - [x] `scripts/build.sh`, `scripts/test.sh`, `scripts/format.sh`
- [x] **0.2 Core primitives**
  - [x] `Result`/`Status`/`Error` on `std::expected`
  - [x] `Event` + thread-safe `EventBus` with wildcard subscriptions
  - [x] Layered `Config` (JSON/JSONC + environment)
  - [x] `Log` facade over spdlog
- [x] **0.3 Plugin API**
  - [x] `ITool`, `ToolDescriptor`, `ToolContext`, `make_tool`
  - [x] `ToolRegistry` (thread-safe)
  - [x] `IPlugin`, `PluginContext`, `PluginMetadata`
  - [x] `PluginManager` (static + `dlopen`, dependency order, safe teardown)
  - [x] C ABI (`abi.h`) with versioned entry symbol
- [x] **0.4 SDK & CLI**
  - [x] `sdk::Client` facade
  - [x] `freecoder` CLI (`info`, `tools`, `call`, `run`)
- [x] **0.5 Tests & example**
  - [x] 22 GoogleTest cases across core/plugin
  - [x] Example dynamic plugin (`plugins/echo`)

**Exit criteria met:** `scripts/test.sh` is green; `freecoder --plugin
build/out/lib tools` lists both a built-in and a dynamically loaded tool.

---

## Phase 1 — Agent runtime [x]

Goal: a working agent loop over the tool API.

- [x] **1.1 Async runtime**
  - [x] Task scheduler / thread pool (`core/scheduler.hpp`)
  - [x] Future/promise type used by tool invocation (`core/future.hpp`)
  - [x] Cooperative cancellation token (`core/cancellation.hpp`), wired through
        `ToolContext`
- [x] **1.2 Agent loop**
  - [x] Agent state machine (idle → planning → acting → observing → done)
  - [x] Step budget, per-step and per-tool timeouts, optional stop-on-error
  - [x] Tool-call parsing and result feedback into the loop
- [x] **1.3 Session store**
  - [x] Message/part model persisted to SQLite (`agent/session.hpp`)
  - [x] Event log replay for sessions
  - [x] Context window accounting and truncation (`estimate_tokens`,
        `truncate_messages`)

**Exit criteria met:** the test suite drives a prompt through a scripted model,
executes a tool call end-to-end, and verifies the transcript is persisted to the
session store. `freecoder agent "<prompt>"` demonstrates the same loop from the
CLI.

---

## Phase 2 — Model & provider layer [x]

- [x] **2.1 Provider abstraction**: `ModelProvider` interface (chat + tool calls)
- [x] **2.2 Implementations**: OpenAI-compatible (`llama-server`, OpenRouter,
      OpenAI) and the Anthropic Messages API, over a pluggable `HttpClient`
- [x] **2.3 Streaming**: SSE parsing feeding the event bus (`model.delta`)
- [x] **2.4 Model registry**: capability/pricing metadata (`ModelRegistry`) and
      `FallbackProvider` retrying across models on retryable errors
- [x] **2.5 Tool-calling bridge**: descriptors ⇄ provider tool schemas, with
      wire-name sanitization and reverse mapping
- [x] **2.6 In-process llama.cpp provider**: `LlamaCppProvider` loads a GGUF
      model directly through the vendored llama.cpp submodule (no server),
      applies the model's chat template, samples tokens and streams `model.delta`
      events, with cooperative cancellation, GPU-layer offload and a configurable
      sampler chain (top-k / top-p / temperature / seed)

**Exit criteria met:** streaming chat with tool calls is covered by tests over a
mock transport for both OpenAI-compatible and Anthropic providers, fallbacks are
tested, and everything is reachable from the CLI
(`freecoder --provider openrouter|anthropic|llama|llamacpp --model … agent "…"`).
`--provider llamacpp --model <path.gguf>` runs generation fully in-process.

---

## Phase 3 — Transports & server [x]

- [x] **3.1 HTTP API**: a REST surface over a built-in HTTP/1.1 server
      (`/health`, `/v1/tools`, `/v1/models`, `/v1/tools/:id/invoke`,
      `/v1/sessions`, `/v1/agent/run`, `/v1/events`)
- [x] **3.2 Streaming transport**: server-sent events for the live event bus and
      for session updates
- [x] **3.3 CLI client/server**: `freecoder serve` plus `--server URL` so many
      clients share one server
- [x] **3.4 MCP client**: connects to Model Context Protocol servers over stdio
      and Streamable HTTP and bridges their tools
- [x] **3.5 Auth**: constant-time Bearer token auth on the server socket
      (`server.token`, `--token`, or `FREECODER_SERVER_TOKEN`); `/health` exempt
- [x] **3.6 TUI**: an interactive terminal surface (`freecoder tui`) driving the
      local engine or a remote server, with streaming output
- [x] **3.7 Multi-turn sessions**: `Client::continue_session`, `session_id`
      continuation on `/v1/agent/run`, and CLI `--session` / `--session-db`

**Exit criteria met:** a remote client can list and invoke tools, run the agent,
create sessions, and stream live events against one server, with optional bearer
authentication. The HTTP server is still best bound to a trusted network.

---

## Phase 4 — Plugin ecosystem [-]

- [x] **4.1 Plugin discovery**: `.freecoder.plugin` JSON manifests, SemVer version
      constraints, dependency-ordered loading (`plugin/manifest.hpp`,
      `PluginManager::load_directory`)
- [-] **4.2 SDK libraries**: C++ authoring SDK (`plugin/sdk.hpp`: `PluginBase` +
      `FREECODER_DEFINE_PLUGIN`); Python/Go/Rust wrappers still pending
- [-] **4.3 Sandboxing**: capability declaration + host allow-list
      (`set_allowed_capabilities`, config `plugins.allowed_capabilities`);
      out-of-process isolation with OS-level limits still pending
- [-] **4.4 Tool packs**: first-party `filetools` plugin
      (`fs.read`/`fs.write`/`fs.list`/`fs.exists`); shell/git/web-search packs
      still pending

**Exit criteria:** a third-party plugin can be authored against the SDK and
loaded from a manifest. Met for C++ (`plugins/filetools`); the Python/Go/Rust
SDK libraries and out-of-process sandboxing remain.

---

## Phase 5 — Hardening & release [ ]

- [ ] **5.1 Performance**: benchmarks, zero-copy serialization, cold-start budget
- [ ] **5.2 Security**: fuzzing the ABI and config parsers, audit trails
- [ ] **5.3 Packaging**: install rules, distro packages, release pipeline
- [ ] **5.4 Docs**: API reference, migration notes, tutorials

**Exit criteria:** CI green under `-DFREECODER_WARNINGS_AS_ERRORS=ON` and
sanitizers; tagged release produced.

---

## Cross-cutting goals

| Goal                    | Target                       |
| ----------------------- | ---------------------------- |
| Cold start              | < 500 ms                     |
| Tool invocation latency | p99 < 50 ms (excluding I/O)  |
| Memory safety           | ASan/UBSan clean in CI       |
| Test coverage           | > 80% of `core` and `plugin` |
| Warnings                | zero under warnings-as-errors |

## Dependency policy

Standard library first. Current approved third-party dependencies:
`nlohmann_json`, `fmt`, `spdlog`, `GTest` (build-time), optionally `OpenSSL`,
`libcurl`, `SQLite3`, and the vendored `llama.cpp` git submodule (used for the
in-process provider in Phase 2.6). New dependencies require review.

## Commit conventions

Conventional Commits (`feat:`, `fix:`, `docs:`, `test:`, `build:`, `refactor:`,
`chore:`). One logical change per commit.
