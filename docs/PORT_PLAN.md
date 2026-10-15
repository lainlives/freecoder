# freecoder Port Plan

A phased plan to port the opencode agent architecture to C++ with a plugin API
and SDK. Phases are ordered; some phases overlap.

Status: `[x]` done · `[-]` in progress · `[ ]` not started.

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

## Phase 1 — Agent runtime [ ]

Goal: a working agent loop over the tool API.

- [ ] **1.1 Async runtime**
  - [ ] Task scheduler / thread pool (`core/scheduler`)
  - [ ] Future/promise type used by tool invocation
  - [ ] Cooperative cancellation token wired through `ToolContext`
- [ ] **1.2 Agent loop**
  - [ ] Agent state machine (idle → planning → acting → observing → done)
  - [ ] Step budget, timeouts, and circuit breakers per step
  - [ ] Tool-call parsing and result feedback into the loop
- [ ] **1.3 Session store**
  - [ ] Message/part model persisted to SQLite
  - [ ] Event log replay for resumable sessions
  - [ ] Context window accounting and truncation

**Exit criteria:** given a prompt and a mock model, the agent completes a tool
call end-to-end and persists the session.

---

## Phase 2 — Model & provider layer [ ]

- [ ] **2.1 Provider abstraction**: `ModelProvider` interface (chat, stream, count tokens)
- [ ] **2.2 Implementations**: OpenAI-compatible, Anthropic, local (llama.cpp) adapters
- [ ] **2.3 Streaming**: SSE/NDJSON parsing feeding the event bus
- [ ] **2.4 Model registry**: capability + pricing metadata, health checks, fallbacks
- [ ] **2.5 Tool-calling bridge**: map descriptors ⇄ provider tool schemas

**Exit criteria:** streaming chat with tool calls against at least one provider.

---

## Phase 3 — Transports & server [ ]

- [ ] **3.1 HTTP API**: JSON-RPC/HTTP surface mirroring the protocol groups
- [ ] **3.2 Streaming transport**: server-sent events for session updates
- [ ] **3.3 Auth**: token/key handling, never logged
- [ ] **3.4 MCP client**: connect to Model Context Protocol servers as tool sources

**Exit criteria:** a remote client can create a session and stream events.

---

## Phase 4 — Plugin ecosystem [ ]

- [ ] **4.1 Plugin discovery**: manifest files, version constraints
- [ ] **4.2 SDK libraries**: Python (pybind11), Go (cgo), Rust (bindgen) wrappers
- [ ] **4.3 Sandboxing**: run untrusted plugins out-of-process with capability limits
- [ ] **4.4 Tool packs**: first-party tools (filesystem, shell, git, web search)

**Exit criteria:** a third-party plugin can be authored against an SDK and loaded.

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
`nlohmann_json`, `fmt`, `spdlog`, `GTest` (build-time), and optionally
`OpenSSL`, `libcurl`, `SQLite3`. New dependencies require review.

## Commit conventions

Conventional Commits (`feat:`, `fix:`, `docs:`, `test:`, `build:`, `refactor:`,
`chore:`). One logical change per commit.
